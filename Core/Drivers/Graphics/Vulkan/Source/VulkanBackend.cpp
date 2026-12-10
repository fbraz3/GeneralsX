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

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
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
inline constexpr size_t kDefaultAttrBufferSize = 64u;

#ifndef VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME
#define VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME "VK_KHR_portability_enumeration"
#endif
#ifndef VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
#define VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR 0x00000001
#endif
#ifndef VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME
#define VK_KHR_PORTABILITY_SUBSET_EXTENSION_NAME "VK_KHR_portability_subset"
#endif

struct RenderPassKey
{
	uint32_t colorFormat = 0u;
	uint32_t depthFormat = 0u;
	uint8_t colorLoadOp = 0u;
	uint8_t depthLoadOp = 0u;
	uint8_t stencilLoadOp = 0u;
	bool isOffscreen = false;

	bool operator==(const RenderPassKey &other) const
	{
		return std::memcmp(this, &other, sizeof(RenderPassKey)) == 0;
	}
};

struct RenderPassKeyHash
{
	size_t operator()(const RenderPassKey &k) const
	{
		const uint8_t *p = reinterpret_cast<const uint8_t *>(&k);
		size_t h = 14695981039346656037ull;
		for (size_t i = 0; i < sizeof(RenderPassKey); ++i)
		{
			h ^= p[i];
			h *= 1099511628211ull;
		}
		return h;
	}
};

struct PipelineKey
{
	bool isFfp = false;
	VkRenderPass renderPass = VK_NULL_HANDLE;
	uint32_t topology = 0u;
	bool alphaBlendEnable = false;
	uint8_t srcBlend = 0u;
	uint8_t dstBlend = 0u;
	uint8_t colorWriteMask = 0x0fu;
	bool depthTestEnable = true;
	bool depthWriteEnable = true;
	uint8_t depthFunc = 0u;
	uint8_t cullMode = 0u;
	bool stencilEnable = false;
	uint8_t stencilFunc = 0u;
	uint8_t stencilFail = 0u;
	uint8_t stencilDepthFail = 0u;
	uint8_t stencilPass = 0u;
	uint8_t stencilReadMask = 0xffu;
	uint8_t stencilWriteMask = 0xffu;
	RHI::GfxVertexLayout layout = {};

	bool operator==(const PipelineKey &other) const
	{
		if (isFfp != other.isFfp ||
			renderPass != other.renderPass ||
			topology != other.topology ||
			alphaBlendEnable != other.alphaBlendEnable ||
			srcBlend != other.srcBlend ||
			dstBlend != other.dstBlend ||
			colorWriteMask != other.colorWriteMask ||
			depthTestEnable != other.depthTestEnable ||
			depthWriteEnable != other.depthWriteEnable ||
			depthFunc != other.depthFunc ||
			cullMode != other.cullMode ||
			stencilEnable != other.stencilEnable ||
			stencilFunc != other.stencilFunc ||
			stencilFail != other.stencilFail ||
			stencilDepthFail != other.stencilDepthFail ||
			stencilPass != other.stencilPass ||
			stencilReadMask != other.stencilReadMask ||
			stencilWriteMask != other.stencilWriteMask)
		{
			return false;
		}
		if (!isFfp)
		{
			return true;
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
		mix(reinterpret_cast<uint64_t>(key.renderPass));
		mix(key.topology);
		mix(key.alphaBlendEnable ? 1ull : 0ull);
		mix(key.srcBlend);
		mix(key.dstBlend);
		mix(key.colorWriteMask);
		mix(key.depthTestEnable ? 1ull : 0ull);
		mix(key.depthWriteEnable ? 1ull : 0ull);
		mix(key.depthFunc);
		mix(key.cullMode);
		mix(key.stencilEnable ? 1ull : 0ull);
		mix(key.stencilFunc);
		mix(key.stencilFail);
		mix(key.stencilDepthFail);
		mix(key.stencilPass);
		mix(key.stencilReadMask);
		mix(key.stencilWriteMask);
		if (key.isFfp)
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
	uint32_t width = 0u;
	uint32_t height = 0u;

	bool operator==(const FramebufferKey &other) const
	{
		return renderPass == other.renderPass &&
			colorView == other.colorView &&
			depthView == other.depthView &&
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
		mix(k.width);
		mix(k.height);
		return h;
	}
};

struct DescriptorKey
{
	std::array<VkImageView, 4> views = {};
	std::array<VkSampler, 4> samplers = {};

	bool operator==(const DescriptorKey &other) const
	{
		return views == other.views && samplers == other.samplers;
	}
};

struct DescriptorKeyHash
{
	size_t operator()(const DescriptorKey &k) const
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

VkBlendFactor toVkBlendFactor(RHI::GfxBlendFactor factor)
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
		default:                          return VK_SAMPLER_ADDRESS_MODE_REPEAT;
	}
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

struct VkBufferAllocation
{
	VkBuffer buffer = VK_NULL_HANDLE;
	VkDeviceMemory memory = VK_NULL_HANDLE;
	void *mapped = nullptr;
	VkDeviceSize size = 0u;
	uint64_t lastUsedFrame = 0u;
};

struct VkTextureResource
{
	VkImage image = VK_NULL_HANDLE;
	VkDeviceMemory memory = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	std::vector<VkImageView> mipViews;
	VkFormat vkFormat = VK_FORMAT_UNDEFINED;
	VkImageLayout currentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	bool isDepth = false;
	RHI::GfxTextureDesc desc;
};

struct VkBufferResource
{
	VkBufferAllocation active;
	std::vector<VkBufferAllocation> pool;
	size_t activePoolIndex = 0u;
	RHI::GfxBufferDesc desc;
};

struct FrameSlot
{
	VkCommandPool cmdPool = VK_NULL_HANDLE;
	VkCommandBuffer cmdBuffer = VK_NULL_HANDLE;
	VkFence inFlightFence = VK_NULL_HANDLE;
	VkSemaphore imageAvailableSem = VK_NULL_HANDLE;
	VkDescriptorPool descPool = VK_NULL_HANDLE;
	VkBufferAllocation uniformRing;
	size_t uniformOffset = 0u;
	VkBufferAllocation canonicalRing;
	size_t canonicalOffset = 0u;
	uint64_t frameId = 0u;
	std::unordered_map<DescriptorKey, VkDescriptorSet, DescriptorKeyHash> descriptorCache;
	std::vector<VkBufferAllocation> retiredBuffers;
};

} // namespace

struct VulkanBackend::Impl
{
	SDL_Window *window = nullptr;
	VulkanFunctions vk;
	VkInstance instance = VK_NULL_HANDLE;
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

	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	VkFormat swapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;
	VkExtent2D swapchainExtent = { 1024u, 768u };
	std::vector<VkImage> swapchainImages;
	std::vector<VkImageView> swapchainViews;
	std::vector<VkImageLayout> swapchainLayouts;
	std::vector<VkSemaphore> renderFinishedSems;
	bool swapchainOutOfDate = false;

	VkImage mainDepthImage = VK_NULL_HANDLE;
	VkDeviceMemory mainDepthMemory = VK_NULL_HANDLE;
	VkImageView mainDepthView = VK_NULL_HANDLE;
	VkImageLayout mainDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;

	VkImage offscreenDepthImage = VK_NULL_HANDLE;
	VkDeviceMemory offscreenDepthMemory = VK_NULL_HANDLE;
	VkImageView offscreenDepthView = VK_NULL_HANDLE;
	VkImageLayout offscreenDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	uint32_t offscreenDepthW = 0u;
	uint32_t offscreenDepthH = 0u;

	VkCommandPool uploadCmdPool = VK_NULL_HANDLE;
	VkCommandBuffer uploadCmdBuffer = VK_NULL_HANDLE;
	VkFence uploadFence = VK_NULL_HANDLE;

	VkShaderModule canonicalVertMod = VK_NULL_HANDLE;
	VkShaderModule ffpVertMod = VK_NULL_HANDLE;
	VkShaderModule combinerFragMod = VK_NULL_HANDLE;
	VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
	VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;

	VkTextureResource whiteTexture;
	VkBufferAllocation defaultAttrBuffer;

	std::array<FrameSlot, kFramesInFlight> frames = {};
	uint32_t frameIndex = 0u;
	uint64_t currentFrameId = 1u;
	uint64_t completedFrameId = 0u;
	size_t uniformAlignment = 256u;

	bool frameStarted = false;
	uint32_t acquiredImageIndex = 0u;
	bool hasAcquiredImage = false;
	bool onscreenTouchedThisFrame = false;

	bool renderPassActive = false;
	VkRenderPass activeRenderPass = VK_NULL_HANDLE;
	RHI::GfxRenderTargetBinding activeTarget = {};
	VkFormat activeColorFormat = VK_FORMAT_B8G8R8A8_UNORM;
	VkFormat activeDepthFormat = VK_FORMAT_D32_SFLOAT_S8_UINT;
	uint32_t targetWidth = 1024u;
	uint32_t targetHeight = 768u;
	RHI::GfxViewport currentViewport = {};
	bool viewportValid = false;

	// Per-render-pass / per-command-buffer cached bindings
	VkPipeline boundPipeline = VK_NULL_HANDLE;
	PipelineKey lastPipelineKey = {};
	bool hasLastPipelineKey = false;
	bool stencilRefSet = false;
	uint32_t boundStencilRef = 0u;
	VkBuffer boundVB = VK_NULL_HANDLE;
	uint32_t boundVBOffset = 0u;
	bool defaultAttrBound = false;
	VkBuffer boundIB = VK_NULL_HANDLE;
	VkIndexType boundIndexType = VK_INDEX_TYPE_UINT16;

	VkDescriptorSet boundDescriptorSet = VK_NULL_HANDLE;
	uint32_t boundVsUboOffset = 0u;
	uint32_t boundPsUboOffset = 0u;
	bool hasLastCombinerUniforms = false;
	RHI::GfxCombinerUniforms lastCombinerUniforms = {};
	bool hasLastVertexBlock = false;
	VulkanVertexUniformBlock lastVertexBlock = {};

	RHI::GfxSwapchainDesc swapchainDesc = {};
	RHI::GfxAdapterInfo cachedAdapterInfo = {};
	std::string lastError;
	bool deviceReady = false;

	std::unordered_map<RHI::TextureHandle, VkTextureResource> textures;
	std::unordered_map<RHI::BufferHandle, VkBufferResource> buffers;
	std::unordered_map<uint64_t, VkSampler> samplerCache;
	std::unordered_map<RenderPassKey, VkRenderPass, RenderPassKeyHash> renderPassCache;
	std::unordered_map<FramebufferKey, VkFramebuffer, FramebufferKeyHash> framebufferCache;
	std::unordered_map<PipelineKey, VkPipeline, PipelineKeyHash> pipelineCache;
	RHI::TextureHandle nextTextureHandle = 1u;
	RHI::BufferHandle nextBufferHandle = 1u;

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

		VkMemoryAllocateInfo mai = {};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = req.size;
		mai.memoryTypeIndex = memType;
		if (vk.vkAllocateMemory(device, &mai, nullptr, &outAlloc.memory) != VK_SUCCESS)
		{
			vk.vkDestroyBuffer(device, outAlloc.buffer, nullptr);
			outAlloc.buffer = VK_NULL_HANDLE;
			return false;
		}

		vk.vkBindBufferMemory(device, outAlloc.buffer, outAlloc.memory, 0u);
		outAlloc.size = size;
		if (mapMemory)
		{
			if (vk.vkMapMemory(device, outAlloc.memory, 0u, size, 0u, &outAlloc.mapped) != VK_SUCCESS)
			{
				destroyBufferAlloc(outAlloc);
				return false;
			}
		}
		return true;
	}

	void destroyBufferAlloc(VkBufferAllocation &alloc)
	{
		if (alloc.mapped && alloc.memory)
		{
			vk.vkUnmapMemory(device, alloc.memory);
			alloc.mapped = nullptr;
		}
		if (alloc.buffer)
		{
			vk.vkDestroyBuffer(device, alloc.buffer, nullptr);
			alloc.buffer = VK_NULL_HANDLE;
		}
		if (alloc.memory)
		{
			vk.vkFreeMemory(device, alloc.memory, nullptr);
			alloc.memory = VK_NULL_HANDLE;
		}
		alloc.size = 0u;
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

		if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
		{
			srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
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
			barrier.srcAccessMask = 0u;
		}

		if (newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
		{
			dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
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
			dstStage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
			barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		}
		else if (newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
		{
			dstStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
			barrier.dstAccessMask = 0u;
		}

		vk.vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
	}

	void resetRenderPassCaches()
	{
		boundPipeline = VK_NULL_HANDLE;
		hasLastPipelineKey = false;
		stencilRefSet = false;
		boundVB = VK_NULL_HANDLE;
		boundVBOffset = 0u;
		defaultAttrBound = false;
		boundIB = VK_NULL_HANDLE;
		boundDescriptorSet = VK_NULL_HANDLE;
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
				auto it = textures.find(activeTarget.colorTexture);
				if (it != textures.end())
				{
					it->second.currentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				}
			}
			resetRenderPassCaches();
		}
	}

	bool createDepthResources(
		uint32_t width,
		uint32_t height,
		VkImage &outImage,
		VkDeviceMemory &outMem,
		VkImageView &outView)
	{
		VkImageCreateInfo ici = {};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = depthFormat;
		ici.extent = { (std::max)(1u, width), (std::max)(1u, height), 1u };
		ici.mipLevels = 1u;
		ici.arrayLayers = 1u;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		if (vk.vkCreateImage(device, &ici, nullptr, &outImage) != VK_SUCCESS)
		{
			return false;
		}

		VkMemoryRequirements req = {};
		vk.vkGetImageMemoryRequirements(device, outImage, &req);
		const uint32_t memType = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		if (memType == UINT32_MAX)
		{
			vk.vkDestroyImage(device, outImage, nullptr);
			outImage = VK_NULL_HANDLE;
			return false;
		}

		VkMemoryAllocateInfo mai = {};
		mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		mai.allocationSize = req.size;
		mai.memoryTypeIndex = memType;
		if (vk.vkAllocateMemory(device, &mai, nullptr, &outMem) != VK_SUCCESS)
		{
			vk.vkDestroyImage(device, outImage, nullptr);
			outImage = VK_NULL_HANDLE;
			return false;
		}
		vk.vkBindImageMemory(device, outImage, outMem, 0u);

		VkImageViewCreateInfo vci = {};
		vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		vci.image = outImage;
		vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vci.format = depthFormat;
		vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
		vci.subresourceRange.baseMipLevel = 0u;
		vci.subresourceRange.levelCount = 1u;
		vci.subresourceRange.baseArrayLayer = 0u;
		vci.subresourceRange.layerCount = 1u;
		if (vk.vkCreateImageView(device, &vci, nullptr, &outView) != VK_SUCCESS)
		{
			vk.vkDestroyImage(device, outImage, nullptr);
			vk.vkFreeMemory(device, outMem, nullptr);
			outImage = VK_NULL_HANDLE;
			outMem = VK_NULL_HANDLE;
			return false;
		}
		return true;
	}

	void destroyDepthResources(VkImage &img, VkDeviceMemory &mem, VkImageView &view)
	{
		if (view)
		{
			for (auto it = framebufferCache.begin(); it != framebufferCache.end(); )
			{
				if (it->first.depthView == view)
				{
					vk.vkDestroyFramebuffer(device, it->second, nullptr);
					it = framebufferCache.erase(it);
				}
				else
				{
					++it;
				}
			}
			vk.vkDestroyImageView(device, view, nullptr);
			view = VK_NULL_HANDLE;
		}
		if (img)
		{
			vk.vkDestroyImage(device, img, nullptr);
			img = VK_NULL_HANDLE;
		}
		if (mem)
		{
			vk.vkFreeMemory(device, mem, nullptr);
			mem = VK_NULL_HANDLE;
		}
	}

	bool createSwapchainObjects()
	{
		VkSurfaceCapabilitiesKHR caps = {};
		if (vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &caps) != VK_SUCCESS)
		{
			lastError = "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed";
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
			if (window)
			{
				int pixW = 0;
				int pixH = 0;
				SDL_GetWindowSizeInPixels(window, &pixW, &pixH);
				if (pixW > 0 && pixH > 0)
				{
					extent.width = static_cast<uint32_t>(pixW);
					extent.height = static_cast<uint32_t>(pixH);
				}
			}
#endif
			extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
			extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
		}
		extent.width = (std::max)(1u, extent.width);
		extent.height = (std::max)(1u, extent.height);

		uint32_t imageCount = caps.minImageCount + 1u;
		if (caps.maxImageCount > 0u && imageCount > caps.maxImageCount)
		{
			imageCount = caps.maxImageCount;
		}

		VkSwapchainCreateInfoKHR sci = {};
		sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
		sci.surface = surface;
		sci.minImageCount = imageCount;
		sci.imageFormat = chosenFormat.format;
		sci.imageColorSpace = chosenFormat.colorSpace;
		sci.imageExtent = extent;
		sci.imageArrayLayers = 1u;
		sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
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
		sci.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
			? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
			: VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
		sci.presentMode = chosenMode;
		sci.clipped = VK_TRUE;

		if (vk.vkCreateSwapchainKHR(device, &sci, nullptr, &swapchain) != VK_SUCCESS)
		{
			lastError = "vkCreateSwapchainKHR failed";
			return false;
		}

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
			ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			ivci.subresourceRange.baseMipLevel = 0u;
			ivci.subresourceRange.levelCount = 1u;
			ivci.subresourceRange.baseArrayLayer = 0u;
			ivci.subresourceRange.layerCount = 1u;
			if (vk.vkCreateImageView(device, &ivci, nullptr, &swapchainViews[i]) != VK_SUCCESS)
			{
				lastError = "vkCreateImageView failed for swapchain image";
				return false;
			}
			VkSemaphoreCreateInfo semInfo = {};
			semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
			if (vk.vkCreateSemaphore(device, &semInfo, nullptr, &renderFinishedSems[i]) != VK_SUCCESS)
			{
				lastError = "vkCreateSemaphore failed for renderFinished";
				return false;
			}
		}

		if (!createDepthResources(swapchainExtent.width, swapchainExtent.height, mainDepthImage, mainDepthMemory, mainDepthView))
		{
			lastError = "Failed to create main Vulkan depth-stencil image";
			return false;
		}
		mainDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		swapchainOutOfDate = false;
		return true;
	}

	void destroySwapchainObjects()
	{
		for (auto it = framebufferCache.begin(); it != framebufferCache.end(); )
		{
			bool matchesSwapchain = (it->first.depthView == mainDepthView);
			if (!matchesSwapchain)
			{
				for (VkImageView sv : swapchainViews)
				{
					if (it->first.colorView == sv)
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

		destroyDepthResources(mainDepthImage, mainDepthMemory, mainDepthView);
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
		if (swapchain)
		{
			vk.vkDestroySwapchainKHR(device, swapchain, nullptr);
			swapchain = VK_NULL_HANDLE;
		}
	}

	bool recreateSwapchain()
	{
		vk.vkDeviceWaitIdle(device);
		destroySwapchainObjects();
		return createSwapchainObjects();
	}

	VkRenderPass getOrCreateRenderPass(const RenderPassKey &key)
	{
		const auto it = renderPassCache.find(key);
		if (it != renderPassCache.end())
		{
			return it->second;
		}

		VkAttachmentDescription attachments[2] = {};
		attachments[0].format = static_cast<VkFormat>(key.colorFormat);
		attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
		attachments[0].loadOp = static_cast<VkAttachmentLoadOp>(key.colorLoadOp);
		attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		attachments[0].finalLayout = key.isOffscreen
			? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
			: VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

		attachments[1].format = static_cast<VkFormat>(key.depthFormat);
		attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
		attachments[1].loadOp = static_cast<VkAttachmentLoadOp>(key.depthLoadOp);
		attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[1].stencilLoadOp = static_cast<VkAttachmentLoadOp>(key.stencilLoadOp);
		attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
		attachments[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkAttachmentReference colorRef = { 0u, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
		VkAttachmentReference depthRef = { 1u, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };

		VkSubpassDescription subpass = {};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1u;
		subpass.pColorAttachments = &colorRef;
		subpass.pDepthStencilAttachment = &depthRef;

		VkSubpassDependency deps[2] = {};
		deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
		deps[0].dstSubpass = 0u;
		deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

		deps[1].srcSubpass = 0u;
		deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
		deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		deps[1].dstStageMask = key.isOffscreen ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
		deps[1].dstAccessMask = key.isOffscreen ? VK_ACCESS_SHADER_READ_BIT : (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);

		VkRenderPassCreateInfo rpci = {};
		rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		rpci.attachmentCount = 2u;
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
		uint32_t width,
		uint32_t height)
	{
		FramebufferKey key{ renderPass, colorView, depthView, width, height };
		const auto it = framebufferCache.find(key);
		if (it != framebufferCache.end())
		{
			return it->second;
		}

		VkImageView views[2] = { colorView, depthView };
		VkFramebufferCreateInfo fbci = {};
		fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
		fbci.renderPass = renderPass;
		fbci.attachmentCount = 2u;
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
		const uint64_t key = static_cast<uint64_t>(state.addressU) |
			(static_cast<uint64_t>(state.addressV) << 3) |
			(static_cast<uint64_t>(state.magFilter) << 6) |
			(static_cast<uint64_t>(state.minFilter) << 8) |
			(static_cast<uint64_t>(state.mipFilter) << 10) |
			(static_cast<uint64_t>(state.mipDisable) << 12) |
			(static_cast<uint64_t>(state.anisotropic) << 13) |
			(static_cast<uint64_t>(state.maxMipLevel & 15u) << 14) |
			(static_cast<uint64_t>(state.maxAnisotropy & 31u) << 18);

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

	VkPipeline getOrCreatePipeline(const PipelineKey &key)
	{
		const auto it = pipelineCache.find(key);
		if (it != pipelineCache.end())
		{
			return it->second;
		}

		VkPipelineShaderStageCreateInfo stages[2] = {};
		stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		stages[0].module = key.isFfp ? ffpVertMod : canonicalVertMod;
		stages[0].pName = "main";
		stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		stages[1].module = combinerFragMod;
		stages[1].pName = "main";

		std::vector<VkVertexInputBindingDescription> bindings;
		std::vector<VkVertexInputAttributeDescription> attrs;
		if (!key.isFfp)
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
		raster.polygonMode = VK_POLYGON_MODE_FILL;
		raster.lineWidth = 1.0f;
		// Shaders negate clipPos.y to map D3D8 Y-up clip space to Vulkan Y-down clip space,
		// so D3D8 clockwise front faces remain clockwise in Vulkan's Y-down framebuffer space.
		raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
		const RHI::GfxCullMode cullMode = static_cast<RHI::GfxCullMode>(key.cullMode);
		if (cullMode == RHI::GfxCullMode::Front)      raster.cullMode = VK_CULL_MODE_FRONT_BIT;
		else if (cullMode == RHI::GfxCullMode::Back)  raster.cullMode = VK_CULL_MODE_BACK_BIT;
		else                                          raster.cullMode = VK_CULL_MODE_NONE;

		VkPipelineMultisampleStateCreateInfo msaa = {};
		msaa.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		msaa.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo ds = {};
		ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		ds.depthTestEnable = VK_TRUE;
		ds.depthWriteEnable = key.depthWriteEnable ? VK_TRUE : VK_FALSE;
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
			st.compareMask = key.stencilReadMask;
			st.writeMask = key.stencilWriteMask;
			ds.front = st;
			ds.back = st;
		}

		VkPipelineColorBlendAttachmentState blendAtt = {};
		blendAtt.blendEnable = key.alphaBlendEnable ? VK_TRUE : VK_FALSE;
		if (key.alphaBlendEnable)
		{
			blendAtt.colorBlendOp = VK_BLEND_OP_ADD;
			blendAtt.alphaBlendOp = VK_BLEND_OP_ADD;
			blendAtt.srcColorBlendFactor = toVkBlendFactor(static_cast<RHI::GfxBlendFactor>(key.srcBlend));
			blendAtt.srcAlphaBlendFactor = blendAtt.srcColorBlendFactor;
			blendAtt.dstColorBlendFactor = toVkBlendFactor(static_cast<RHI::GfxBlendFactor>(key.dstBlend));
			blendAtt.dstAlphaBlendFactor = blendAtt.dstColorBlendFactor;
		}
		if (key.colorWriteMask & RHI::GfxColorWrite_Red)   blendAtt.colorWriteMask |= VK_COLOR_COMPONENT_R_BIT;
		if (key.colorWriteMask & RHI::GfxColorWrite_Green) blendAtt.colorWriteMask |= VK_COLOR_COMPONENT_G_BIT;
		if (key.colorWriteMask & RHI::GfxColorWrite_Blue)  blendAtt.colorWriteMask |= VK_COLOR_COMPONENT_B_BIT;
		if (key.colorWriteMask & RHI::GfxColorWrite_Alpha) blendAtt.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;

		VkPipelineColorBlendStateCreateInfo blend = {};
		blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		blend.attachmentCount = 1u;
		blend.pAttachments = &blendAtt;

		const VkDynamicState dynStates[3] = {
			VK_DYNAMIC_STATE_VIEWPORT,
			VK_DYNAMIC_STATE_SCISSOR,
			VK_DYNAMIC_STATE_STENCIL_REFERENCE
		};
		VkPipelineDynamicStateCreateInfo dyn = {};
		dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dyn.dynamicStateCount = 3u;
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
		pci.renderPass = key.renderPass;

		VkPipeline pipeline = VK_NULL_HANDLE;
		if (vk.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1u, &pci, nullptr, &pipeline) != VK_SUCCESS)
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

		vx = std::clamp(vx, 0.0, static_cast<double>(pixW));
		vy = std::clamp(vy, 0.0, static_cast<double>(pixH));
		if (vx + vw > static_cast<double>(pixW)) vw = (std::max)(1.0, static_cast<double>(pixW) - vx);
		if (vy + vh > static_cast<double>(pixH)) vh = (std::max)(1.0, static_cast<double>(pixH) - vy);

		VkViewport vp = {};
		vp.x = static_cast<float>(vx);
		vp.y = static_cast<float>(vy);
		vp.width = static_cast<float>(vw);
		vp.height = static_cast<float>(vh);
		vp.minDepth = viewport.minZ;
		vp.maxDepth = viewport.maxZ;

		VkRect2D scissor = {};
		scissor.offset = { static_cast<int32_t>(vx), static_cast<int32_t>(vy) };
		scissor.extent = { static_cast<uint32_t>(vw), static_cast<uint32_t>(vh) };

		VkCommandBuffer cmd = frames[frameIndex].cmdBuffer;
		vk.vkCmdSetViewport(cmd, 0u, 1u, &vp);
		vk.vkCmdSetScissor(cmd, 0u, 1u, &scissor);
	}

	bool allocateUniformSlice(size_t bytes, uint32_t &outOffset)
	{
		FrameSlot &slot = frames[frameIndex];
		const size_t aligned = ((bytes + uniformAlignment - 1u) / uniformAlignment) * uniformAlignment;
		if (slot.uniformOffset + aligned > kUniformRingBytes)
		{
			lastError = "Vulkan uniform ring buffer exhausted in single frame";
			return false;
		}
		outOffset = static_cast<uint32_t>(slot.uniformOffset);
		slot.uniformOffset += aligned;
		return true;
	}

	bool allocateCanonicalSlice(size_t bytes, size_t align, size_t &outOffset)
	{
		FrameSlot &slot = frames[frameIndex];
		const size_t start = ((slot.canonicalOffset + align - 1u) / align) * align;
		if (start + bytes > slot.canonicalRing.size)
		{
			const size_t newCap = (std::max)(static_cast<size_t>(slot.canonicalRing.size) * 2u, start + bytes);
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
			if (slot.canonicalOffset > 0u && slot.canonicalRing.mapped)
			{
				std::memcpy(fresh.mapped, slot.canonicalRing.mapped, slot.canonicalOffset);
			}
			slot.retiredBuffers.push_back(slot.canonicalRing);
			slot.canonicalRing = fresh;
		}
		outOffset = start;
		slot.canonicalOffset = start + bytes;
		return true;
	}

	VkDescriptorSet getOrAllocateDescriptorSet(const RHI::GfxDrawBindings &bindings)
	{
		DescriptorKey dkey;
		for (uint32_t stage = 0u; stage < 4u; ++stage)
		{
			VkImageView view = whiteTexture.view;
			if (bindings.textures[stage] != RHI::kInvalidTexture)
			{
				const auto it = textures.find(bindings.textures[stage]);
				if (it != textures.end() && it->second.view)
				{
					view = it->second.view;
				}
			}
			dkey.views[stage] = view;
			dkey.samplers[stage] = getOrCreateSampler(bindings.samplers[stage]);
		}

		FrameSlot &slot = frames[frameIndex];
		const auto it = slot.descriptorCache.find(dkey);
		if (it != slot.descriptorCache.end())
		{
			return it->second;
		}

		VkDescriptorSetAllocateInfo dsai = {};
		dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
		dsai.descriptorPool = slot.descPool;
		dsai.descriptorSetCount = 1u;
		dsai.pSetLayouts = &descriptorSetLayout;

		VkDescriptorSet set = VK_NULL_HANDLE;
		if (vk.vkAllocateDescriptorSets(device, &dsai, &set) != VK_SUCCESS)
		{
			return VK_NULL_HANDLE;
		}

		VkDescriptorBufferInfo vsBufInfo = { slot.uniformRing.buffer, 0u, sizeof(VulkanVertexUniformBlock) };
		VkDescriptorBufferInfo psBufInfo = { slot.uniformRing.buffer, 0u, sizeof(RHI::GfxCombinerUniforms) };
		VkDescriptorImageInfo imgInfos[4] = {};
		for (uint32_t s = 0u; s < 4u; ++s)
		{
			imgInfos[s].sampler = dkey.samplers[s];
			imgInfos[s].imageView = dkey.views[s];
			imgInfos[s].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}

		VkWriteDescriptorSet writes[6] = {};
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

		for (uint32_t s = 0u; s < 4u; ++s)
		{
			writes[2u + s].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[2u + s].dstSet = set;
			writes[2u + s].dstBinding = 2u + s;
			writes[2u + s].descriptorCount = 1u;
			writes[2u + s].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			writes[2u + s].pImageInfo = &imgInfos[s];
		}

		vk.vkUpdateDescriptorSets(device, 6u, writes, 0u, nullptr);
		slot.descriptorCache.emplace(dkey, set);
		return set;
	}

	bool bindPipelineAndDescriptors(
		bool isFfp,
		const RHI::GfxPipelineState &pipeline,
		const RHI::GfxVertexLayout *vertexLayout,
		const RHI::GfxDrawBindings &bindings,
		const RHI::GfxVertexUniforms *vertexUniforms)
	{
		PipelineKey pkey;
		pkey.isFfp = isFfp;
		pkey.renderPass = activeRenderPass;
		pkey.topology = static_cast<uint32_t>(toVkTopology(pipeline.topology));
		pkey.alphaBlendEnable = pipeline.alphaBlendEnable;
		pkey.srcBlend = static_cast<uint8_t>(pipeline.srcBlend);
		pkey.dstBlend = static_cast<uint8_t>(pipeline.dstBlend);
		pkey.colorWriteMask = static_cast<uint8_t>(pipeline.colorWriteMask & 0x0fu);
		pkey.depthTestEnable = pipeline.depthTestEnable;
		pkey.depthWriteEnable = pipeline.depthWriteEnable;
		pkey.depthFunc = static_cast<uint8_t>(pipeline.depthFunc);
		pkey.cullMode = static_cast<uint8_t>(pipeline.cullMode);
		pkey.stencilEnable = pipeline.stencilEnable;
		pkey.stencilFunc = static_cast<uint8_t>(pipeline.stencilFunc);
		pkey.stencilFail = static_cast<uint8_t>(pipeline.stencilFail);
		pkey.stencilDepthFail = static_cast<uint8_t>(pipeline.stencilDepthFail);
		pkey.stencilPass = static_cast<uint8_t>(pipeline.stencilPass);
		pkey.stencilReadMask = static_cast<uint8_t>(pipeline.stencilReadMask & 0xffu);
		pkey.stencilWriteMask = static_cast<uint8_t>(pipeline.stencilWriteMask & 0xffu);
		if (isFfp && vertexLayout)
		{
			pkey.layout = *vertexLayout;
		}

		VkCommandBuffer cmd = frames[frameIndex].cmdBuffer;
		if (!hasLastPipelineKey || !(pkey == lastPipelineKey))
		{
			VkPipeline pso = getOrCreatePipeline(pkey);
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

		if (pipeline.stencilEnable)
		{
			const uint32_t ref = pipeline.stencilRef & 0xffu;
			if (!stencilRefSet || ref != boundStencilRef)
			{
				vk.vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, ref);
				boundStencilRef = ref;
				stencilRefSet = true;
			}
		}

		if (isFfp && vertexUniforms)
		{
			const uint32_t fvfFlags = fvfFlagsFromLayout(*vertexLayout);
			const VulkanVertexUniformBlock vsBlock = packVulkanVertexUniformBlock(*vertexUniforms, fvfFlags);
			if (!hasLastVertexBlock || std::memcmp(&vsBlock, &lastVertexBlock, sizeof(vsBlock)) != 0)
			{
				uint32_t offset = 0u;
				if (!allocateUniformSlice(sizeof(VulkanVertexUniformBlock), offset))
				{
					return false;
				}
				std::memcpy(static_cast<uint8_t *>(frames[frameIndex].uniformRing.mapped) + offset,
					&vsBlock, sizeof(VulkanVertexUniformBlock));
				boundVsUboOffset = offset;
				lastVertexBlock = vsBlock;
				hasLastVertexBlock = true;
			}
		}

		if (!hasLastCombinerUniforms ||
			std::memcmp(&bindings.uniforms, &lastCombinerUniforms, sizeof(bindings.uniforms)) != 0)
		{
			uint32_t offset = 0u;
			if (!allocateUniformSlice(sizeof(RHI::GfxCombinerUniforms), offset))
			{
				return false;
			}
			std::memcpy(static_cast<uint8_t *>(frames[frameIndex].uniformRing.mapped) + offset,
				&bindings.uniforms, sizeof(RHI::GfxCombinerUniforms));
			boundPsUboOffset = offset;
			lastCombinerUniforms = bindings.uniforms;
			hasLastCombinerUniforms = true;
		}

		VkDescriptorSet set = getOrAllocateDescriptorSet(bindings);
		if (!set)
		{
			return false;
		}

		const uint32_t dynOffsets[2] = { boundVsUboOffset, boundPsUboOffset };
		vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
			0u, 1u, &set, 2u, dynOffsets);
		boundDescriptorSet = set;
		return true;
	}
};

VulkanBackend::VulkanBackend() :
	m_impl(std::make_unique<Impl>())
{
}

VulkanBackend::~VulkanBackend()
{
	destroyDevice();
}

const std::string &VulkanBackend::lastError() const
{
	return m_impl->lastError;
}

bool VulkanBackend::initializeAdapter()
{
	if (m_impl->instance)
	{
		return true;
	}

	if (!loadVulkanGlobal(m_impl->vk, m_impl->lastError))
	{
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}

#ifdef SAGE_USE_SDL3
	Uint32 sdlExtCount = 0u;
	const char *const *sdlExts = SDL_Vulkan_GetInstanceExtensions(&sdlExtCount);
	if (!sdlExts || sdlExtCount == 0u)
	{
		m_impl->lastError = std::string("SDL_Vulkan_GetInstanceExtensions failed: ") + SDL_GetError();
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
		m_impl->lastError = "vkCreateInstance failed";
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}
	if (!loadVulkanInstance(m_impl->vk, m_impl->instance, m_impl->lastError))
	{
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		m_impl->vk.vkDestroyInstance(m_impl->instance, nullptr);
		m_impl->instance = VK_NULL_HANDLE;
		return false;
	}

	uint32_t deviceCount = 0u;
	m_impl->vk.vkEnumeratePhysicalDevices(m_impl->instance, &deviceCount, nullptr);
	if (deviceCount == 0u)
	{
		m_impl->lastError = "No Vulkan physical devices found";
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}
	std::vector<VkPhysicalDevice> physDevices(deviceCount);
	m_impl->vk.vkEnumeratePhysicalDevices(m_impl->instance, &deviceCount, physDevices.data());

	std::vector<GpuCandidate> candidates;
	candidates.reserve(deviceCount);
	for (VkPhysicalDevice dev : physDevices)
	{
		VkPhysicalDeviceProperties props = {};
		VkPhysicalDeviceMemoryProperties mem = {};
		m_impl->vk.vkGetPhysicalDeviceProperties(dev, &props);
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
	}

	const int best = chooseBestGpu(candidates.data(), candidates.size());
	const size_t chosenIndex = (best >= 0) ? static_cast<size_t>(best) : 0u;
	m_impl->physicalDevice = physDevices[chosenIndex];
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
	info.supportsBCCompression = (m_impl->physFeatures.textureCompressionBC == VK_TRUE);
	info.supportsMSAA4x = false;
	info.supportsGpuFixedFunction = true;
	info.defaultDisplayMode = { 1024u, 768u, 60u };

	const SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
	if (primaryDisplay != 0)
	{
		if (const SDL_DisplayMode *desktopMode = SDL_GetDesktopDisplayMode(primaryDisplay))
		{
			if (desktopMode->w > 0 && desktopMode->h > 0)
			{
				info.defaultDisplayMode = {
					static_cast<uint32_t>(desktopMode->w),
					static_cast<uint32_t>(desktopMode->h),
					desktopMode->refresh_rate > 0.0f ? static_cast<uint32_t>(desktopMode->refresh_rate + 0.5f) : 60u
				};
			}
		}

		int modeCount = 0;
		SDL_DisplayMode **modes = SDL_GetFullscreenDisplayModes(primaryDisplay, &modeCount);
		if (modes)
		{
			for (int i = 0; i < modeCount; ++i)
			{
				const SDL_DisplayMode *mode = modes[i];
				if (!mode || mode->w < 800 || mode->h < 600)
				{
					continue;
				}
				const uint32_t w = static_cast<uint32_t>(mode->w);
				const uint32_t h = static_cast<uint32_t>(mode->h);
				const bool duplicate = std::any_of(
					info.displayModes.begin(),
					info.displayModes.end(),
					[w, h](const RHI::GfxDisplayMode &existing) {
						return existing.width == w && existing.height == h;
					});
				if (!duplicate)
				{
					info.displayModes.push_back({
						w,
						h,
						mode->refresh_rate > 0.0f ? static_cast<uint32_t>(mode->refresh_rate + 0.5f) : 60u
					});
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
	m_impl->lastError = "VulkanBackend requires SAGE_USE_SDL3=ON";
	return false;
#endif
}

RHI::GfxAdapterInfo VulkanBackend::queryAdapterInfo() const
{
	return m_impl->cachedAdapterInfo;
}

bool VulkanBackend::createDevice(const RHI::GfxSwapchainDesc &desc)
{
	destroyDevice();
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
		m_impl->lastError = "No active SDL_Window available for Vulkan surface creation";
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		return false;
	}

	if (!SDL_Vulkan_CreateSurface(m_impl->window, m_impl->instance, nullptr, &m_impl->surface))
	{
		m_impl->lastError = std::string("SDL_Vulkan_CreateSurface failed: ") + SDL_GetError();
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
	for (uint32_t i = 0u; i < qCount; ++i)
	{
		const bool hasGraphics = (qProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
		VkBool32 hasPresent = VK_FALSE;
		m_impl->vk.vkGetPhysicalDeviceSurfaceSupportKHR(m_impl->physicalDevice, i, m_impl->surface, &hasPresent);
		if (hasGraphics && hasPresent)
		{
			m_impl->graphicsQueueFamily = i;
			m_impl->presentQueueFamily = i;
			break;
		}
		if (hasGraphics && m_impl->graphicsQueueFamily == UINT32_MAX)
		{
			m_impl->graphicsQueueFamily = i;
		}
		if (hasPresent && m_impl->presentQueueFamily == UINT32_MAX)
		{
			m_impl->presentQueueFamily = i;
		}
	}
	if (m_impl->graphicsQueueFamily == UINT32_MAX || m_impl->presentQueueFamily == UINT32_MAX)
	{
		m_impl->lastError = "No suitable Vulkan graphics/present queue family found";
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

	VkDeviceCreateInfo dci = {};
	dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	dci.queueCreateInfoCount = uniqueQueues;
	dci.pQueueCreateInfos = queueInfos;
	dci.enabledExtensionCount = static_cast<uint32_t>(enabledDevExts.size());
	dci.ppEnabledExtensionNames = enabledDevExts.data();
	dci.pEnabledFeatures = &enabledFeatures;

	if (m_impl->vk.vkCreateDevice(m_impl->physicalDevice, &dci, nullptr, &m_impl->device) != VK_SUCCESS)
	{
		m_impl->lastError = "vkCreateDevice failed";
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		destroyDevice();
		return false;
	}
	if (!loadVulkanDevice(m_impl->vk, m_impl->device, m_impl->lastError))
	{
		fprintf(stderr, "ERROR: VulkanBackend - %s\n", m_impl->lastError.c_str());
		destroyDevice();
		return false;
	}

	m_impl->vk.vkGetDeviceQueue(m_impl->device, m_impl->graphicsQueueFamily, 0u, &m_impl->graphicsQueue);
	m_impl->vk.vkGetDeviceQueue(m_impl->device, m_impl->presentQueueFamily, 0u, &m_impl->presentQueue);
	m_impl->uniformAlignment = (std::max)(size_t{ 256u }, static_cast<size_t>(m_impl->physProps.limits.minUniformBufferOffsetAlignment));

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
		m_impl->lastError = "Failed to create Vulkan upload command pool";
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
		!makeShaderModule(getCombinerFragSpirv(), m_impl->combinerFragMod))
	{
		m_impl->lastError = "Failed to create Vulkan SPIR-V shader modules";
		destroyDevice();
		return false;
	}

	VkDescriptorSetLayoutBinding layoutBindings[6] = {};
	layoutBindings[0] = { 0u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1u, VK_SHADER_STAGE_VERTEX_BIT, nullptr };
	layoutBindings[1] = { 1u, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	layoutBindings[2] = { 2u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	layoutBindings[3] = { 3u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	layoutBindings[4] = { 4u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	layoutBindings[5] = { 5u, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1u, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
	VkDescriptorSetLayoutCreateInfo dslci = {};
	dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
	dslci.bindingCount = 6u;
	dslci.pBindings = layoutBindings;
	if (m_impl->vk.vkCreateDescriptorSetLayout(m_impl->device, &dslci, nullptr, &m_impl->descriptorSetLayout) != VK_SUCCESS)
	{
		m_impl->lastError = "Failed to create VkDescriptorSetLayout";
		destroyDevice();
		return false;
	}

	VkPipelineLayoutCreateInfo plci = {};
	plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
	plci.setLayoutCount = 1u;
	plci.pSetLayouts = &m_impl->descriptorSetLayout;
	if (m_impl->vk.vkCreatePipelineLayout(m_impl->device, &plci, nullptr, &m_impl->pipelineLayout) != VK_SUCCESS)
	{
		m_impl->lastError = "Failed to create VkPipelineLayout";
		destroyDevice();
		return false;
	}

	const float defaultAttrs[12] = {
		0.0f, 0.0f, 1.0f, 0.0f,
		1.0f, 1.0f, 1.0f, 1.0f,
		0.0f, 0.0f, 0.0f, 1.0f
	};
	if (!m_impl->createBufferAlloc(
			kDefaultAttrBufferSize,
			VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			true,
			m_impl->defaultAttrBuffer))
	{
		m_impl->lastError = "Failed to allocate Vulkan default vertex attribute buffer";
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
		m_impl->lastError = "Failed to create Vulkan 1x1 white image";
		destroyDevice();
		return false;
	}
	VkMemoryRequirements whiteReq = {};
	m_impl->vk.vkGetImageMemoryRequirements(m_impl->device, m_impl->whiteTexture.image, &whiteReq);
	const uint32_t whiteMemType = m_impl->findMemoryType(whiteReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	VkMemoryAllocateInfo whiteMai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, whiteReq.size, whiteMemType };
	m_impl->vk.vkAllocateMemory(m_impl->device, &whiteMai, nullptr, &m_impl->whiteTexture.memory);
	m_impl->vk.vkBindImageMemory(m_impl->device, m_impl->whiteTexture.image, m_impl->whiteTexture.memory, 0u);
	VkImageViewCreateInfo whiteVci = {};
	whiteVci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	whiteVci.image = m_impl->whiteTexture.image;
	whiteVci.viewType = VK_IMAGE_VIEW_TYPE_2D;
	whiteVci.format = VK_FORMAT_R8G8B8A8_UNORM;
	whiteVci.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u };
	m_impl->vk.vkCreateImageView(m_impl->device, &whiteVci, nullptr, &m_impl->whiteTexture.view);
	m_impl->whiteTexture.vkFormat = VK_FORMAT_R8G8B8A8_UNORM;

	VkBufferAllocation staging;
	m_impl->createBufferAlloc(4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true, staging);
	const uint8_t whiteBytes[4] = { 255, 255, 255, 255 };
	std::memcpy(staging.mapped, whiteBytes, 4u);

	VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
	m_impl->vk.vkBeginCommandBuffer(m_impl->uploadCmdBuffer, &cbi);
	m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, m_impl->whiteTexture.image, VK_IMAGE_ASPECT_COLOR_BIT,
		0u, 1u, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkBufferImageCopy region = {};
	region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u };
	region.imageExtent = { 1u, 1u, 1u };
	m_impl->vk.vkCmdCopyBufferToImage(m_impl->uploadCmdBuffer, staging.buffer, m_impl->whiteTexture.image,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &region);
	m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, m_impl->whiteTexture.image, VK_IMAGE_ASPECT_COLOR_BIT,
		0u, 1u, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	m_impl->vk.vkEndCommandBuffer(m_impl->uploadCmdBuffer);
	VkSubmitInfo sub = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	sub.commandBufferCount = 1u;
	sub.pCommandBuffers = &m_impl->uploadCmdBuffer;
	m_impl->vk.vkQueueSubmit(m_impl->graphicsQueue, 1u, &sub, m_impl->uploadFence);
	m_impl->vk.vkWaitForFences(m_impl->device, 1u, &m_impl->uploadFence, VK_TRUE, UINT64_MAX);
	m_impl->vk.vkResetFences(m_impl->device, 1u, &m_impl->uploadFence);
	m_impl->destroyBufferAlloc(staging);
	m_impl->whiteTexture.currentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

	for (uint32_t i = 0u; i < kFramesInFlight; ++i)
	{
		FrameSlot &slot = m_impl->frames[i];
		VkCommandPoolCreateInfo cpci = {};
		cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		cpci.queueFamilyIndex = m_impl->graphicsQueueFamily;
		m_impl->vk.vkCreateCommandPool(m_impl->device, &cpci, nullptr, &slot.cmdPool);
		VkCommandBufferAllocateInfo cbai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, slot.cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u };
		m_impl->vk.vkAllocateCommandBuffers(m_impl->device, &cbai, &slot.cmdBuffer);

		VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT };
		m_impl->vk.vkCreateFence(m_impl->device, &fci, nullptr, &slot.inFlightFence);
		VkSemaphoreCreateInfo sci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0u };
		m_impl->vk.vkCreateSemaphore(m_impl->device, &sci, nullptr, &slot.imageAvailableSem);

		const VkDescriptorPoolSize poolSizes[2] = {
			{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 8192u },
			{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16384u }
		};
		VkDescriptorPoolCreateInfo dpci = {};
		dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		dpci.maxSets = 4096u;
		dpci.poolSizeCount = 2u;
		dpci.pPoolSizes = poolSizes;
		m_impl->vk.vkCreateDescriptorPool(m_impl->device, &dpci, nullptr, &slot.descPool);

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
				slot.canonicalRing))
		{
			m_impl->lastError = "Failed to allocate Vulkan per-frame ring buffers";
			destroyDevice();
			return false;
		}
	}

	m_impl->frameIndex = 0u;
	m_impl->currentFrameId = 1u;
	m_impl->completedFrameId = 0u;
	m_impl->frameStarted = false;
	m_impl->hasAcquiredImage = false;
	m_impl->onscreenTouchedThisFrame = false;
	m_impl->renderPassActive = false;
	m_impl->targetWidth = m_impl->swapchainDesc.width;
	m_impl->targetHeight = m_impl->swapchainDesc.height;
	m_impl->currentViewport = { 0u, 0u, m_impl->targetWidth, m_impl->targetHeight, 0.0f, 1.0f };
	m_impl->deviceReady = true;

	fprintf(stderr, "INFO: Native Vulkan 1.1 backend initialized (Device: %s, Swapchain: %ux%u, BC: %s)\n",
		m_impl->physProps.deviceName,
		m_impl->swapchainExtent.width,
		m_impl->swapchainExtent.height,
		m_impl->cachedAdapterInfo.supportsBCCompression ? "yes" : "no");
	return true;
#else
	m_impl->lastError = "VulkanBackend requires SAGE_USE_SDL3=ON";
	return false;
#endif
}

void VulkanBackend::destroyDevice()
{
	if (m_impl->device)
	{
		m_impl->vk.vkDeviceWaitIdle(m_impl->device);

		for (auto &[handle, tex] : m_impl->textures)
		{
			(void)handle;
			for (VkImageView mv : tex.mipViews)
			{
				if (mv) m_impl->vk.vkDestroyImageView(m_impl->device, mv, nullptr);
			}
			if (tex.view) m_impl->vk.vkDestroyImageView(m_impl->device, tex.view, nullptr);
			if (tex.image) m_impl->vk.vkDestroyImage(m_impl->device, tex.image, nullptr);
			if (tex.memory) m_impl->vk.vkFreeMemory(m_impl->device, tex.memory, nullptr);
		}
		m_impl->textures.clear();

		for (auto &[handle, buf] : m_impl->buffers)
		{
			(void)handle;
			for (VkBufferAllocation &alloc : buf.pool)
			{
				m_impl->destroyBufferAlloc(alloc);
			}
		}
		m_impl->buffers.clear();

		for (FrameSlot &slot : m_impl->frames)
		{
			for (VkBufferAllocation &alloc : slot.retiredBuffers)
			{
				m_impl->destroyBufferAlloc(alloc);
			}
			slot.retiredBuffers.clear();
			m_impl->destroyBufferAlloc(slot.uniformRing);
			m_impl->destroyBufferAlloc(slot.canonicalRing);
			slot.descriptorCache.clear();
			if (slot.descPool) m_impl->vk.vkDestroyDescriptorPool(m_impl->device, slot.descPool, nullptr);
			if (slot.imageAvailableSem) m_impl->vk.vkDestroySemaphore(m_impl->device, slot.imageAvailableSem, nullptr);
			if (slot.inFlightFence) m_impl->vk.vkDestroyFence(m_impl->device, slot.inFlightFence, nullptr);
			if (slot.cmdPool) m_impl->vk.vkDestroyCommandPool(m_impl->device, slot.cmdPool, nullptr);
			slot = {};
		}

		for (auto &[key, samp] : m_impl->samplerCache)
		{
			(void)key;
			if (samp) m_impl->vk.vkDestroySampler(m_impl->device, samp, nullptr);
		}
		m_impl->samplerCache.clear();

		for (auto &[key, pso] : m_impl->pipelineCache)
		{
			(void)key;
			if (pso) m_impl->vk.vkDestroyPipeline(m_impl->device, pso, nullptr);
		}
		m_impl->pipelineCache.clear();

		for (auto &[key, fb] : m_impl->framebufferCache)
		{
			(void)key;
			if (fb) m_impl->vk.vkDestroyFramebuffer(m_impl->device, fb, nullptr);
		}
		m_impl->framebufferCache.clear();

		for (auto &[key, rp] : m_impl->renderPassCache)
		{
			(void)key;
			if (rp) m_impl->vk.vkDestroyRenderPass(m_impl->device, rp, nullptr);
		}
		m_impl->renderPassCache.clear();

		m_impl->destroyDepthResources(m_impl->offscreenDepthImage, m_impl->offscreenDepthMemory, m_impl->offscreenDepthView);
		m_impl->offscreenDepthW = 0u;
		m_impl->offscreenDepthH = 0u;
		m_impl->destroySwapchainObjects();

		m_impl->destroyBufferAlloc(m_impl->defaultAttrBuffer);
		if (m_impl->whiteTexture.view) m_impl->vk.vkDestroyImageView(m_impl->device, m_impl->whiteTexture.view, nullptr);
		if (m_impl->whiteTexture.image) m_impl->vk.vkDestroyImage(m_impl->device, m_impl->whiteTexture.image, nullptr);
		if (m_impl->whiteTexture.memory) m_impl->vk.vkFreeMemory(m_impl->device, m_impl->whiteTexture.memory, nullptr);
		m_impl->whiteTexture = {};

		if (m_impl->pipelineLayout) m_impl->vk.vkDestroyPipelineLayout(m_impl->device, m_impl->pipelineLayout, nullptr);
		m_impl->pipelineLayout = VK_NULL_HANDLE;
		if (m_impl->descriptorSetLayout) m_impl->vk.vkDestroyDescriptorSetLayout(m_impl->device, m_impl->descriptorSetLayout, nullptr);
		m_impl->descriptorSetLayout = VK_NULL_HANDLE;
		if (m_impl->canonicalVertMod) m_impl->vk.vkDestroyShaderModule(m_impl->device, m_impl->canonicalVertMod, nullptr);
		m_impl->canonicalVertMod = VK_NULL_HANDLE;
		if (m_impl->ffpVertMod) m_impl->vk.vkDestroyShaderModule(m_impl->device, m_impl->ffpVertMod, nullptr);
		m_impl->ffpVertMod = VK_NULL_HANDLE;
		if (m_impl->combinerFragMod) m_impl->vk.vkDestroyShaderModule(m_impl->device, m_impl->combinerFragMod, nullptr);
		m_impl->combinerFragMod = VK_NULL_HANDLE;

		if (m_impl->uploadFence) m_impl->vk.vkDestroyFence(m_impl->device, m_impl->uploadFence, nullptr);
		m_impl->uploadFence = VK_NULL_HANDLE;
		if (m_impl->uploadCmdPool) m_impl->vk.vkDestroyCommandPool(m_impl->device, m_impl->uploadCmdPool, nullptr);
		m_impl->uploadCmdPool = VK_NULL_HANDLE;
		m_impl->uploadCmdBuffer = VK_NULL_HANDLE;

		m_impl->vk.vkDestroyDevice(m_impl->device, nullptr);
		m_impl->device = VK_NULL_HANDLE;
	}

	if (m_impl->surface && m_impl->instance)
	{
		m_impl->vk.vkDestroySurfaceKHR(m_impl->instance, m_impl->surface, nullptr);
		m_impl->surface = VK_NULL_HANDLE;
	}
	if (m_impl->instance)
	{
		m_impl->vk.vkDestroyInstance(m_impl->instance, nullptr);
		m_impl->instance = VK_NULL_HANDLE;
	}

	m_impl->window = nullptr;
	m_impl->physicalDevice = VK_NULL_HANDLE;
	m_impl->graphicsQueue = VK_NULL_HANDLE;
	m_impl->presentQueue = VK_NULL_HANDLE;
	m_impl->frameStarted = false;
	m_impl->hasAcquiredImage = false;
	m_impl->renderPassActive = false;
	m_impl->activeRenderPass = VK_NULL_HANDLE;
	m_impl->deviceReady = false;
}

bool VulkanBackend::resetDevice(const RHI::GfxSwapchainDesc &desc)
{
	if (!m_impl->deviceReady)
	{
		return false;
	}
	m_impl->swapchainDesc = desc;
	if (!m_impl->swapchainDesc.width) m_impl->swapchainDesc.width = 1024u;
	if (!m_impl->swapchainDesc.height) m_impl->swapchainDesc.height = 768u;
	m_impl->frameStarted = false;
	m_impl->hasAcquiredImage = false;
	m_impl->renderPassActive = false;
	m_impl->activeRenderPass = VK_NULL_HANDLE;
	m_impl->resetRenderPassCaches();
	if (!m_impl->recreateSwapchain())
	{
		return false;
	}
	m_impl->targetWidth = m_impl->swapchainDesc.width;
	m_impl->targetHeight = m_impl->swapchainDesc.height;
	m_impl->currentViewport = { 0u, 0u, m_impl->targetWidth, m_impl->targetHeight, 0.0f, 1.0f };
	return true;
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
		ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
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

	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, memType };
	if (m_impl->vk.vkAllocateMemory(m_impl->device, &mai, nullptr, &mem) != VK_SUCCESS)
	{
		m_impl->vk.vkDestroyImage(m_impl->device, img, nullptr);
		return RHI::kInvalidTexture;
	}
	m_impl->vk.vkBindImageMemory(m_impl->device, img, mem, 0u);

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
		m_impl->vk.vkFreeMemory(m_impl->device, mem, nullptr);
		return RHI::kInvalidTexture;
	}

	VkTextureResource res;
	res.image = img;
	res.memory = mem;
	res.view = fullView;
	res.vkFormat = vkFmt;
	res.currentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	res.isDepth = isDepth;
	res.desc = desc;
	res.desc.mipLevels = mipLevels;
	res.mipViews.resize(mipLevels, VK_NULL_HANDLE);
	res.mipViews[0] = fullView;
	for (uint32_t m = 1u; m < mipLevels; ++m)
	{
		if (mipLevels > 1u && ((desc.usage & RHI::GfxTextureUsage_RenderTarget) || isDepth))
		{
			vci.subresourceRange = { aspect, m, 1u, 0u, 1u };
			m_impl->vk.vkCreateImageView(m_impl->device, &vci, nullptr, &res.mipViews[m]);
		}
	}

	// Ensure offscreen/sampled color images start in SHADER_READ_ONLY_OPTIMAL if sampled before upload
	if (!isDepth && (desc.usage & RHI::GfxTextureUsage_RenderTarget))
	{
		VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
		m_impl->vk.vkBeginCommandBuffer(m_impl->uploadCmdBuffer, &cbi);
		m_impl->cmdTransitionImage(m_impl->uploadCmdBuffer, img, aspect, 0u, mipLevels,
			VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		m_impl->vk.vkEndCommandBuffer(m_impl->uploadCmdBuffer);
		VkSubmitInfo sub = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
		sub.commandBufferCount = 1u;
		sub.pCommandBuffers = &m_impl->uploadCmdBuffer;
		m_impl->vk.vkQueueSubmit(m_impl->graphicsQueue, 1u, &sub, m_impl->uploadFence);
		m_impl->vk.vkWaitForFences(m_impl->device, 1u, &m_impl->uploadFence, VK_TRUE, UINT64_MAX);
		m_impl->vk.vkResetFences(m_impl->device, 1u, &m_impl->uploadFence);
		res.currentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	}

	const RHI::TextureHandle handle = m_impl->nextTextureHandle++;
	m_impl->textures.emplace(handle, std::move(res));
	return handle;
}

void VulkanBackend::destroyTexture(RHI::TextureHandle handle)
{
	const auto it = m_impl->textures.find(handle);
	if (it == m_impl->textures.end())
	{
		return;
	}
	if (m_impl->renderPassActive &&
		(m_impl->activeTarget.colorTexture == handle || m_impl->activeTarget.depthTexture == handle))
	{
		m_impl->endActiveRenderPass();
	}
	m_impl->vk.vkDeviceWaitIdle(m_impl->device);

	VkTextureResource &res = it->second;
	for (auto fbIt = m_impl->framebufferCache.begin(); fbIt != m_impl->framebufferCache.end(); )
	{
		bool used = (fbIt->first.colorView == res.view || fbIt->first.depthView == res.view);
		if (!used)
		{
			for (VkImageView mv : res.mipViews)
			{
				if (mv && (fbIt->first.colorView == mv || fbIt->first.depthView == mv))
				{
					used = true;
					break;
				}
			}
		}
		if (used)
		{
			m_impl->vk.vkDestroyFramebuffer(m_impl->device, fbIt->second, nullptr);
			fbIt = m_impl->framebufferCache.erase(fbIt);
		}
		else
		{
			++fbIt;
		}
	}

	for (size_t i = 1u; i < res.mipViews.size(); ++i)
	{
		if (res.mipViews[i]) m_impl->vk.vkDestroyImageView(m_impl->device, res.mipViews[i], nullptr);
	}
	if (res.view) m_impl->vk.vkDestroyImageView(m_impl->device, res.view, nullptr);
	if (res.image) m_impl->vk.vkDestroyImage(m_impl->device, res.image, nullptr);
	if (res.memory) m_impl->vk.vkFreeMemory(m_impl->device, res.memory, nullptr);
	m_impl->textures.erase(it);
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
	const auto it = m_impl->textures.find(handle);
	if (it == m_impl->textures.end() || !it->second.image || !data || !width || !height || !rowCount)
	{
		return false;
	}
	VkTextureResource &res = it->second;
	if (mipLevel >= res.desc.mipLevels || res.isDepth)
	{
		return false;
	}

	const bool compressed = isCompressedFormat(res.desc.format);
	const uint32_t tightRowBytes = compressed
		? ((std::max)(1u, (width + 3u) / 4u) * (res.desc.format == RHI::GfxPixelFormat::BC1RGBAUnorm ? 8u : 16u))
		: (width * 4u);
	const size_t tightBytes = static_cast<size_t>(tightRowBytes) * rowCount;

	VkBufferAllocation staging;
	if (!m_impl->createBufferAlloc(
			tightBytes,
			VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			true,
			staging))
	{
		return false;
	}

	if (rowPitch == tightRowBytes)
	{
		std::memcpy(staging.mapped, data, tightBytes);
	}
	else
	{
		uint8_t *dst = static_cast<uint8_t *>(staging.mapped);
		for (uint32_t y = 0u; y < rowCount; ++y)
		{
			std::memcpy(dst + static_cast<size_t>(y) * tightRowBytes,
				data + static_cast<size_t>(y) * rowPitch, tightRowBytes);
		}
	}

	VkCommandBufferBeginInfo cbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
	m_impl->vk.vkBeginCommandBuffer(m_impl->uploadCmdBuffer, &cbi);
	m_impl->cmdTransitionImage(
		m_impl->uploadCmdBuffer,
		res.image,
		VK_IMAGE_ASPECT_COLOR_BIT,
		0u,
		res.desc.mipLevels,
		res.currentLayout,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

	VkBufferImageCopy region = {};
	region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mipLevel, 0u, 1u };
	region.imageExtent = { width, height, 1u };
	m_impl->vk.vkCmdCopyBufferToImage(
		m_impl->uploadCmdBuffer,
		staging.buffer,
		res.image,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		1u,
		&region);

	m_impl->cmdTransitionImage(
		m_impl->uploadCmdBuffer,
		res.image,
		VK_IMAGE_ASPECT_COLOR_BIT,
		0u,
		res.desc.mipLevels,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	m_impl->vk.vkEndCommandBuffer(m_impl->uploadCmdBuffer);

	VkSubmitInfo sub = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	sub.commandBufferCount = 1u;
	sub.pCommandBuffers = &m_impl->uploadCmdBuffer;
	m_impl->vk.vkQueueSubmit(m_impl->graphicsQueue, 1u, &sub, m_impl->uploadFence);
	m_impl->vk.vkWaitForFences(m_impl->device, 1u, &m_impl->uploadFence, VK_TRUE, UINT64_MAX);
	m_impl->vk.vkResetFences(m_impl->device, 1u, &m_impl->uploadFence);
	m_impl->destroyBufferAlloc(staging);
	res.currentLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	return true;
}

RHI::BufferHandle VulkanBackend::createBuffer(const RHI::GfxBufferDesc &desc)
{
	if (!m_impl->deviceReady || !desc.sizeBytes)
	{
		return RHI::kInvalidBuffer;
	}
	const VkBufferUsageFlags usage = (desc.type == RHI::GfxBufferType::Index)
		? VK_BUFFER_USAGE_INDEX_BUFFER_BIT
		: VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;

	VkBufferAllocation alloc;
	if (!m_impl->createBufferAlloc(
			desc.sizeBytes,
			usage,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
			true,
			alloc))
	{
		return RHI::kInvalidBuffer;
	}

	const RHI::BufferHandle handle = m_impl->nextBufferHandle++;
	VkBufferResource res;
	res.active = alloc;
	res.pool.push_back(alloc);
	res.activePoolIndex = 0u;
	res.desc = desc;
	m_impl->buffers.emplace(handle, std::move(res));
	return handle;
}

void VulkanBackend::destroyBuffer(RHI::BufferHandle handle)
{
	const auto it = m_impl->buffers.find(handle);
	if (it == m_impl->buffers.end())
	{
		return;
	}
	for (VkBufferAllocation &alloc : it->second.pool)
	{
		if (m_impl->boundVB == alloc.buffer) m_impl->boundVB = VK_NULL_HANDLE;
		if (m_impl->boundIB == alloc.buffer) m_impl->boundIB = VK_NULL_HANDLE;
		m_impl->frames[m_impl->frameIndex].retiredBuffers.push_back(alloc);
	}
	m_impl->buffers.erase(it);
}

bool VulkanBackend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	const auto it = m_impl->buffers.find(handle);
	if (it == m_impl->buffers.end() || !it->second.active.buffer || !data || !sizeBytes)
	{
		return false;
	}
	VkBufferResource &res = it->second;
	if (static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
	{
		return false;
	}

	if (mode == RHI::GfxBufferUpdateMode::Discard)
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

bool VulkanBackend::beginPass(
	const RHI::GfxRenderTargetBinding &target,
	const RHI::GfxViewport &viewport,
	const RHI::GfxClearParams &clear)
{
	if (!m_impl->deviceReady)
	{
		return false;
	}

	if (m_impl->frameStarted && m_impl->renderPassActive && clear.flags == RHI::GfxClear_None)
	{
		const bool sameTarget =
			target.colorTexture == m_impl->activeTarget.colorTexture &&
			target.colorMipLevel == m_impl->activeTarget.colorMipLevel &&
			target.depthTexture == m_impl->activeTarget.depthTexture &&
			target.depthMipLevel == m_impl->activeTarget.depthMipLevel &&
			target.useDefaultDepth == m_impl->activeTarget.useDefaultDepth;
		if (sameTarget)
		{
			if (!m_impl->viewportValid || !viewportsEqual(viewport, m_impl->currentViewport))
			{
				m_impl->applyViewportScaled(viewport);
			}
			return true;
		}
	}

	if (!m_impl->frameStarted)
	{
		if (m_impl->swapchainOutOfDate && !m_impl->recreateSwapchain())
		{
			return false;
		}

		FrameSlot &slot = m_impl->frames[m_impl->frameIndex];
		m_impl->vk.vkWaitForFences(m_impl->device, 1u, &slot.inFlightFence, VK_TRUE, UINT64_MAX);
		m_impl->completedFrameId = (std::max)(m_impl->completedFrameId, slot.frameId);
		for (VkBufferAllocation &retired : slot.retiredBuffers)
		{
			m_impl->destroyBufferAlloc(retired);
		}
		slot.retiredBuffers.clear();

		VkResult acq = m_impl->vk.vkAcquireNextImageKHR(
			m_impl->device,
			m_impl->swapchain,
			UINT64_MAX,
			slot.imageAvailableSem,
			VK_NULL_HANDLE,
			&m_impl->acquiredImageIndex);
		if (acq == VK_ERROR_OUT_OF_DATE_KHR)
		{
			if (!m_impl->recreateSwapchain())
			{
				return false;
			}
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
			m_impl->lastError = "vkAcquireNextImageKHR failed";
			return false;
		}

		m_impl->vk.vkResetFences(m_impl->device, 1u, &slot.inFlightFence);
		m_impl->vk.vkResetCommandPool(m_impl->device, slot.cmdPool, 0u);
		m_impl->vk.vkResetDescriptorPool(m_impl->device, slot.descPool, 0u);
		slot.descriptorCache.clear();
		slot.uniformOffset = 0u;
		slot.canonicalOffset = 0u;

		VkCommandBufferBeginInfo cbi = {};
		cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		if (m_impl->vk.vkBeginCommandBuffer(slot.cmdBuffer, &cbi) != VK_SUCCESS)
		{
			m_impl->lastError = "vkBeginCommandBuffer failed";
			return false;
		}

		m_impl->frameStarted = true;
		m_impl->hasAcquiredImage = true;
		m_impl->onscreenTouchedThisFrame = false;
		m_impl->hasLastVertexBlock = false;
		m_impl->hasLastCombinerUniforms = false;
	}

	m_impl->endActiveRenderPass();

	VkCommandBuffer cmd = m_impl->frames[m_impl->frameIndex].cmdBuffer;
	const bool isOffscreen = (target.colorTexture != RHI::kInvalidTexture);
	VkImageView colorView = VK_NULL_HANDLE;
	VkImageView depthView = VK_NULL_HANDLE;
	uint32_t fbW = 0u;
	uint32_t fbH = 0u;

	bool clearColor = (clear.flags & RHI::GfxClear_Color) != 0;
	bool clearDepth = (clear.flags & RHI::GfxClear_Depth) != 0;
	bool clearStencil = (clear.flags & RHI::GfxClear_Stencil) != 0;

	if (isOffscreen)
	{
		const auto colorIt = m_impl->textures.find(target.colorTexture);
		if (colorIt == m_impl->textures.end() || !colorIt->second.image)
		{
			return false;
		}
		VkTextureResource &cRes = colorIt->second;
		const uint32_t mip = (std::min)(target.colorMipLevel, cRes.desc.mipLevels - 1u);
		colorView = cRes.mipViews[mip] ? cRes.mipViews[mip] : cRes.view;
		fbW = (std::max)(1u, cRes.desc.width >> mip);
		fbH = (std::max)(1u, cRes.desc.height >> mip);
		m_impl->targetWidth = fbW;
		m_impl->targetHeight = fbH;
		m_impl->activeColorFormat = cRes.vkFormat;

		if (cRes.currentLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			m_impl->cmdTransitionImage(cmd, cRes.image, VK_IMAGE_ASPECT_COLOR_BIT,
				0u, cRes.desc.mipLevels, cRes.currentLayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
			cRes.currentLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		}

		if (target.depthTexture != RHI::kInvalidTexture)
		{
			const auto depthIt = m_impl->textures.find(target.depthTexture);
			if (depthIt != m_impl->textures.end() && depthIt->second.image &&
				depthIt->second.desc.width == fbW && depthIt->second.desc.height == fbH)
			{
				VkTextureResource &dRes = depthIt->second;
				const uint32_t dMip = (std::min)(target.depthMipLevel, dRes.desc.mipLevels - 1u);
				depthView = dRes.mipViews[dMip] ? dRes.mipViews[dMip] : dRes.view;
				if (dRes.currentLayout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
				{
					m_impl->cmdTransitionImage(cmd, dRes.image, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
						0u, dRes.desc.mipLevels, dRes.currentLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
					dRes.currentLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
				}
			}
		}
		if (!depthView)
		{
			if (!m_impl->offscreenDepthImage || m_impl->offscreenDepthW != fbW || m_impl->offscreenDepthH != fbH)
			{
				m_impl->destroyDepthResources(m_impl->offscreenDepthImage, m_impl->offscreenDepthMemory, m_impl->offscreenDepthView);
				if (!m_impl->createDepthResources(fbW, fbH, m_impl->offscreenDepthImage, m_impl->offscreenDepthMemory, m_impl->offscreenDepthView))
				{
					return false;
				}
				m_impl->offscreenDepthW = fbW;
				m_impl->offscreenDepthH = fbH;
				m_impl->offscreenDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			}
			if (m_impl->offscreenDepthLayout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
			{
				m_impl->cmdTransitionImage(cmd, m_impl->offscreenDepthImage, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
					0u, 1u, m_impl->offscreenDepthLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
				m_impl->offscreenDepthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			}
			depthView = m_impl->offscreenDepthView;
		}
		m_impl->activeDepthFormat = m_impl->depthFormat;
	}
	else
	{
		const uint32_t imgIdx = m_impl->acquiredImageIndex;
		colorView = m_impl->swapchainViews[imgIdx];
		fbW = m_impl->swapchainExtent.width;
		fbH = m_impl->swapchainExtent.height;
		m_impl->targetWidth = m_impl->swapchainDesc.width ? m_impl->swapchainDesc.width : fbW;
		m_impl->targetHeight = m_impl->swapchainDesc.height ? m_impl->swapchainDesc.height : fbH;
		m_impl->activeColorFormat = m_impl->swapchainFormat;
		m_impl->activeDepthFormat = m_impl->depthFormat;
		depthView = m_impl->mainDepthView;

		if (!m_impl->onscreenTouchedThisFrame)
		{
			clearColor = true;
			clearDepth = true;
			clearStencil = true;
			m_impl->onscreenTouchedThisFrame = true;
		}

		if (m_impl->swapchainLayouts[imgIdx] != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
		{
			m_impl->cmdTransitionImage(cmd, m_impl->swapchainImages[imgIdx], VK_IMAGE_ASPECT_COLOR_BIT,
				0u, 1u, m_impl->swapchainLayouts[imgIdx], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
			m_impl->swapchainLayouts[imgIdx] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		}
		if (m_impl->mainDepthLayout != VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
		{
			m_impl->cmdTransitionImage(cmd, m_impl->mainDepthImage, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT,
				0u, 1u, m_impl->mainDepthLayout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
			m_impl->mainDepthLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		}
	}

	RenderPassKey rpKey;
	rpKey.colorFormat = static_cast<uint32_t>(m_impl->activeColorFormat);
	rpKey.depthFormat = static_cast<uint32_t>(m_impl->activeDepthFormat);
	rpKey.colorLoadOp = static_cast<uint8_t>(clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD);
	rpKey.depthLoadOp = static_cast<uint8_t>(clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD);
	rpKey.stencilLoadOp = static_cast<uint8_t>(clearStencil ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD);
	rpKey.isOffscreen = isOffscreen;

	VkRenderPass rp = m_impl->getOrCreateRenderPass(rpKey);
	VkFramebuffer fb = m_impl->getOrCreateFramebuffer(rp, colorView, depthView, fbW, fbH);
	if (!rp || !fb)
	{
		return false;
	}

	VkClearValue clearValues[2] = {};
	clearValues[0].color.float32[0] = (clear.flags & RHI::GfxClear_Color) ? clear.color[0] : 0.0f;
	clearValues[0].color.float32[1] = (clear.flags & RHI::GfxClear_Color) ? clear.color[1] : 0.0f;
	clearValues[0].color.float32[2] = (clear.flags & RHI::GfxClear_Color) ? clear.color[2] : 0.0f;
	clearValues[0].color.float32[3] = (clear.flags & RHI::GfxClear_Color) ? clear.color[3] : 1.0f;
	clearValues[1].depthStencil.depth = (clear.flags & RHI::GfxClear_Depth) ? clear.depth : 1.0f;
	clearValues[1].depthStencil.stencil = (clear.flags & RHI::GfxClear_Stencil) ? clear.stencil : 0u;

	VkRenderPassBeginInfo rpbi = {};
	rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
	rpbi.renderPass = rp;
	rpbi.framebuffer = fb;
	rpbi.renderArea = { { 0, 0 }, { fbW, fbH } };
	rpbi.clearValueCount = 2u;
	rpbi.pClearValues = clearValues;

	m_impl->vk.vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
	m_impl->renderPassActive = true;
	m_impl->activeRenderPass = rp;
	m_impl->activeTarget = target;
	m_impl->resetRenderPassCaches();
	m_impl->applyViewportScaled(viewport);
	return true;
}

void VulkanBackend::endPass()
{
	m_impl->endActiveRenderPass();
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
	if (!m_impl->deviceReady || !m_impl->renderPassActive || !vertices || !vertexCount)
	{
		return false;
	}

	if (!m_impl->bindPipelineAndDescriptors(false, pipeline, nullptr, bindings, nullptr))
	{
		return false;
	}

	const size_t vertexBytes = static_cast<size_t>(vertexCount) * sizeof(RHI::GfxCanonicalVertex);
	size_t vertexOffset = 0u;
	if (!m_impl->allocateCanonicalSlice(vertexBytes, 16u, vertexOffset))
	{
		return false;
	}
	FrameSlot &slot = m_impl->frames[m_impl->frameIndex];
	std::memcpy(static_cast<uint8_t *>(slot.canonicalRing.mapped) + vertexOffset, vertices, vertexBytes);

	VkCommandBuffer cmd = slot.cmdBuffer;
	const VkDeviceSize vbOffset = vertexOffset;
	m_impl->vk.vkCmdBindVertexBuffers(cmd, 0u, 1u, &slot.canonicalRing.buffer, &vbOffset);
	m_impl->boundVB = slot.canonicalRing.buffer;
	m_impl->boundVBOffset = static_cast<uint32_t>(vertexOffset);
	m_impl->defaultAttrBound = false;

	if (indices && indexCount)
	{
		const size_t indexBytes = static_cast<size_t>(indexCount) * sizeof(uint32_t);
		size_t indexOffset = 0u;
		if (!m_impl->allocateCanonicalSlice(indexBytes, 4u, indexOffset))
		{
			return false;
		}
		std::memcpy(static_cast<uint8_t *>(slot.canonicalRing.mapped) + indexOffset, indices, indexBytes);
		m_impl->vk.vkCmdBindIndexBuffer(cmd, slot.canonicalRing.buffer, indexOffset, VK_INDEX_TYPE_UINT32);
		m_impl->boundIB = slot.canonicalRing.buffer;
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
	if (!m_impl->deviceReady || !m_impl->renderPassActive || draw.vertexBuffer == RHI::kInvalidBuffer)
	{
		return false;
	}

	auto vbIt = m_impl->buffers.find(draw.vertexBuffer);
	if (vbIt == m_impl->buffers.end() || !vbIt->second.active.buffer)
	{
		return false;
	}

	const bool indexed = (draw.indexBuffer != RHI::kInvalidBuffer && draw.indexCount > 0u);
	VkBuffer indexBuf = VK_NULL_HANDLE;
	if (indexed)
	{
		auto ibIt = m_impl->buffers.find(draw.indexBuffer);
		if (ibIt == m_impl->buffers.end() || !ibIt->second.active.buffer)
		{
			return false;
		}
		indexBuf = ibIt->second.active.buffer;
		ibIt->second.pool[ibIt->second.activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
	}

	if (!m_impl->bindPipelineAndDescriptors(true, draw.pipeline, &draw.vertexLayout, draw.bindings, &draw.vertexUniforms))
	{
		return false;
	}

	VkCommandBuffer cmd = m_impl->frames[m_impl->frameIndex].cmdBuffer;
	vbIt->second.pool[vbIt->second.activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
	VkBuffer vb = vbIt->second.active.buffer;

	if (m_impl->boundVB != vb || m_impl->boundVBOffset != draw.vertexOffsetBytes || !m_impl->defaultAttrBound)
	{
		const VkBuffer vbs[2] = { vb, m_impl->defaultAttrBuffer.buffer };
		const VkDeviceSize offsets[2] = { draw.vertexOffsetBytes, 0u };
		m_impl->vk.vkCmdBindVertexBuffers(cmd, 0u, 2u, vbs, offsets);
		m_impl->boundVB = vb;
		m_impl->boundVBOffset = draw.vertexOffsetBytes;
		m_impl->defaultAttrBound = true;
	}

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
			1u,
			draw.indexStart,
			draw.baseVertex,
			0u);
	}
	else
	{
		m_impl->vk.vkCmdDraw(cmd, draw.vertexCount, 1u, 0u, 0u);
	}
	return true;
}

bool VulkanBackend::present()
{
	if (!m_impl->deviceReady)
	{
		return false;
	}

	m_impl->endActiveRenderPass();

	if (m_impl->frameStarted && m_impl->hasAcquiredImage)
	{
		FrameSlot &slot = m_impl->frames[m_impl->frameIndex];
		const uint32_t imgIdx = m_impl->acquiredImageIndex;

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

		m_impl->vk.vkEndCommandBuffer(slot.cmdBuffer);

		const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
		VkSemaphore renderFinished = m_impl->renderFinishedSems[imgIdx];
		VkSubmitInfo submit = {};
		submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
		submit.waitSemaphoreCount = 1u;
		submit.pWaitSemaphores = &slot.imageAvailableSem;
		submit.pWaitDstStageMask = &waitStage;
		submit.commandBufferCount = 1u;
		submit.pCommandBuffers = &slot.cmdBuffer;
		submit.signalSemaphoreCount = 1u;
		submit.pSignalSemaphores = &renderFinished;

		if (m_impl->vk.vkQueueSubmit(m_impl->graphicsQueue, 1u, &submit, slot.inFlightFence) != VK_SUCCESS)
		{
			m_impl->lastError = "vkQueueSubmit failed";
			return false;
		}
		slot.frameId = m_impl->currentFrameId++;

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

		m_impl->frameStarted = false;
		m_impl->hasAcquiredImage = false;
		m_impl->frameIndex = (m_impl->frameIndex + 1u) % kFramesInFlight;
	}

	return true;
}

} // namespace Vulkan
} // namespace Graphics
} // namespace GeneralsX
