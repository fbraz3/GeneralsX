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
//  MetalBackend.mm
//  IGfxBackend implementation backed by native Apple Metal via SDL3
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3B Metal backend
//
////////////////////////////////////////////////////////////////////////////////

#include "MetalBackend.h"
#include "MetalShaders.h"

#include "GraphicsDriver/GpuSelection.h"
#include "GraphicsDriver/GraphicsDriver.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#endif

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#if !__has_feature(objc_arc)
#error "MetalBackend.mm must be compiled with ARC (-fobjc-arc)"
#endif

#include <dispatch/dispatch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace Metal
{
namespace
{

inline constexpr uint32_t kFramesInFlight      = 3u;
inline constexpr size_t kUniformRingBytes      = 6u * 1024u * 1024u;
inline constexpr size_t kCanonicalRingBytes    = 4u * 1024u * 1024u;
inline constexpr size_t kUniformAlignment      = 256u;
inline constexpr size_t kDefaultAttrBufferSize = 64u;

struct PipelineKey
{
	bool isFfp = false;
	uint32_t colorFormat = 0u;
	uint32_t depthFormat = 0u;
	bool alphaBlendEnable = false;
	uint8_t srcBlend = 0u;
	uint8_t dstBlend = 0u;
	uint8_t colorWriteMask = 0x0fu;
	RHI::GfxVertexLayout layout = {};

	bool operator==(const PipelineKey &other) const
	{
		if (isFfp != other.isFfp ||
			colorFormat != other.colorFormat ||
			depthFormat != other.depthFormat ||
			alphaBlendEnable != other.alphaBlendEnable ||
			srcBlend != other.srcBlend ||
			dstBlend != other.dstBlend ||
			colorWriteMask != other.colorWriteMask)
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
		mix(key.colorFormat);
		mix(key.depthFormat);
		mix(key.alphaBlendEnable ? 1ull : 0ull);
		mix(key.srcBlend);
		mix(key.dstBlend);
		mix(key.colorWriteMask);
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

struct DepthStencilKey
{
	bool depthTestEnable = true;
	bool depthWriteEnable = true;
	uint8_t depthFunc = 0u;
	bool stencilEnable = false;
	uint8_t stencilFunc = 0u;
	uint8_t stencilFail = 0u;
	uint8_t stencilDepthFail = 0u;
	uint8_t stencilPass = 0u;
	uint8_t stencilReadMask = 0xffu;
	uint8_t stencilWriteMask = 0xffu;

	bool operator==(const DepthStencilKey &other) const
	{
		return std::memcmp(this, &other, sizeof(DepthStencilKey)) == 0;
	}
};

struct DepthStencilKeyHash
{
	size_t operator()(const DepthStencilKey &key) const
	{
		const uint8_t *bytes = reinterpret_cast<const uint8_t *>(&key);
		size_t h = 14695981039346656037ull;
		for (size_t i = 0; i < sizeof(DepthStencilKey); ++i)
		{
			h ^= bytes[i];
			h *= 1099511628211ull;
		}
		return h;
	}
};

MTLBlendFactor toMTLBlendFactor(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::Zero:        return MTLBlendFactorZero;
		case RHI::GfxBlendFactor::One:         return MTLBlendFactorOne;
		case RHI::GfxBlendFactor::SrcColor:    return MTLBlendFactorSourceColor;
		case RHI::GfxBlendFactor::InvSrcColor: return MTLBlendFactorOneMinusSourceColor;
		case RHI::GfxBlendFactor::SrcAlpha:    return MTLBlendFactorSourceAlpha;
		case RHI::GfxBlendFactor::InvSrcAlpha: return MTLBlendFactorOneMinusSourceAlpha;
		case RHI::GfxBlendFactor::DstAlpha:    return MTLBlendFactorDestinationAlpha;
		case RHI::GfxBlendFactor::InvDstAlpha: return MTLBlendFactorOneMinusDestinationAlpha;
		case RHI::GfxBlendFactor::DstColor:    return MTLBlendFactorDestinationColor;
		case RHI::GfxBlendFactor::InvDstColor: return MTLBlendFactorOneMinusDestinationColor;
		default:                               return MTLBlendFactorOne;
	}
}

MTLCompareFunction toMTLCompareFunc(RHI::GfxCompareFunc func)
{
	switch (func)
	{
		case RHI::GfxCompareFunc::Never:        return MTLCompareFunctionNever;
		case RHI::GfxCompareFunc::Less:         return MTLCompareFunctionLess;
		case RHI::GfxCompareFunc::Equal:        return MTLCompareFunctionEqual;
		case RHI::GfxCompareFunc::LessEqual:    return MTLCompareFunctionLessEqual;
		case RHI::GfxCompareFunc::Greater:      return MTLCompareFunctionGreater;
		case RHI::GfxCompareFunc::NotEqual:     return MTLCompareFunctionNotEqual;
		case RHI::GfxCompareFunc::GreaterEqual: return MTLCompareFunctionGreaterEqual;
		default:                                return MTLCompareFunctionAlways;
	}
}

MTLStencilOperation toMTLStencilOp(RHI::GfxStencilOp op)
{
	switch (op)
	{
		case RHI::GfxStencilOp::Zero:     return MTLStencilOperationZero;
		case RHI::GfxStencilOp::Replace:  return MTLStencilOperationReplace;
		case RHI::GfxStencilOp::IncrSat:  return MTLStencilOperationIncrementClamp;
		case RHI::GfxStencilOp::DecrSat:  return MTLStencilOperationDecrementClamp;
		case RHI::GfxStencilOp::Invert:   return MTLStencilOperationInvert;
		case RHI::GfxStencilOp::IncrWrap: return MTLStencilOperationIncrementWrap;
		case RHI::GfxStencilOp::DecrWrap: return MTLStencilOperationDecrementWrap;
		default:                          return MTLStencilOperationKeep;
	}
}

MTLSamplerAddressMode toMTLAddressMode(RHI::GfxAddressMode mode)
{
	switch (mode)
	{
		case RHI::GfxAddressMode::Mirror: return MTLSamplerAddressModeMirrorRepeat;
		case RHI::GfxAddressMode::Clamp:  return MTLSamplerAddressModeClampToEdge;
		default:                          return MTLSamplerAddressModeRepeat;
	}
}

MTLPrimitiveType toMTLPrimitiveType(RHI::GfxPrimitiveTopology topology)
{
	switch (topology)
	{
		case RHI::GfxPrimitiveTopology::PointList:     return MTLPrimitiveTypePoint;
		case RHI::GfxPrimitiveTopology::LineList:      return MTLPrimitiveTypeLine;
		case RHI::GfxPrimitiveTopology::LineStrip:     return MTLPrimitiveTypeLineStrip;
		case RHI::GfxPrimitiveTopology::TriangleStrip: return MTLPrimitiveTypeTriangleStrip;
		case RHI::GfxPrimitiveTopology::TriangleList:
		default:                                       return MTLPrimitiveTypeTriangle;
	}
}

MTLPixelFormat toMTLPixelFormat(RHI::GfxPixelFormat format)
{
	switch (format)
	{
		case RHI::GfxPixelFormat::RGBA8Unorm:     return MTLPixelFormatRGBA8Unorm;
		case RHI::GfxPixelFormat::BGRA8Unorm:     return MTLPixelFormatBGRA8Unorm;
		case RHI::GfxPixelFormat::BC1RGBAUnorm:   return MTLPixelFormatBC1_RGBA;
		case RHI::GfxPixelFormat::BC2RGBAUnorm:   return MTLPixelFormatBC2_RGBA;
		case RHI::GfxPixelFormat::BC3RGBAUnorm:   return MTLPixelFormatBC3_RGBA;
		case RHI::GfxPixelFormat::Depth24Stencil8: return MTLPixelFormatDepth32Float_Stencil8;
		default:                                  return MTLPixelFormatInvalid;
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

MTLVertexFormat toMTLVertexFormat(RHI::GfxVertexAttrFormat format)
{
	switch (format)
	{
		case RHI::GfxVertexAttrFormat::Float1:     return MTLVertexFormatFloat;
		case RHI::GfxVertexAttrFormat::Float2:     return MTLVertexFormatFloat2;
		case RHI::GfxVertexAttrFormat::Float3:     return MTLVertexFormatFloat3;
		case RHI::GfxVertexAttrFormat::Float4:     return MTLVertexFormatFloat4;
		case RHI::GfxVertexAttrFormat::ColorBGRA8: return MTLVertexFormatUChar4Normalized;
		default:                                   return MTLVertexFormatFloat4;
	}
}

uint32_t fvfFlagsFromLayout(const RHI::GfxVertexLayout &layout)
{
	uint32_t flags = layout.preTransformed ? kMetalFvfFlag_PreTransformed : 0u;
	for (uint32_t i = 0u; i < layout.attributeCount; ++i)
	{
		switch (layout.attributes[i].semantic)
		{
			case RHI::GfxVertexAttrSemantic::Normal:   flags |= kMetalFvfFlag_HasNormal; break;
			case RHI::GfxVertexAttrSemantic::Diffuse:  flags |= kMetalFvfFlag_HasDiffuse; break;
			case RHI::GfxVertexAttrSemantic::Specular: flags |= kMetalFvfFlag_HasSpecular; break;
			default: break;
		}
	}
	return flags;
}

id<MTLDevice> selectBestMetalDevice()
{
	NSArray<id<MTLDevice>> *devices = MTLCopyAllDevices();
	if (devices && [devices count] > 0)
	{
		std::vector<GpuCandidate> candidates;
		candidates.reserve([devices count]);
		for (id<MTLDevice> dev in devices)
		{
			GpuCandidate candidate;
			candidate.name = dev.name ? [dev.name UTF8String] : "Metal GPU";
			if (@available(macOS 10.15, *))
			{
				candidate.kind = dev.hasUnifiedMemory ? GpuDeviceKind::Integrated : GpuDeviceKind::Discrete;
			}
			else
			{
				candidate.kind = dev.isLowPower ? GpuDeviceKind::Integrated : GpuDeviceKind::Discrete;
			}
			candidate.dedicatedVideoMemory = static_cast<uint64_t>(dev.recommendedMaxWorkingSetSize);
			candidates.push_back(candidate);
		}
		const int best = chooseBestGpu(candidates.data(), candidates.size());
		if (best >= 0 && static_cast<NSUInteger>(best) < [devices count])
		{
			return devices[static_cast<NSUInteger>(best)];
		}
	}
	return MTLCreateSystemDefaultDevice();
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

struct MTLTextureResource
{
	id<MTLTexture> texture = nil;
	RHI::GfxTextureDesc desc;
	MTLPixelFormat mtlFormat = MTLPixelFormatInvalid;
};

struct PooledBuffer
{
	id<MTLBuffer> buffer = nil;
	uint64_t lastUsedFrame = 0u;
};

struct MTLBufferResource
{
	id<MTLBuffer> buffer = nil;
	RHI::GfxBufferDesc desc;
	std::vector<PooledBuffer> pool;
	size_t activePoolIndex = 0u;
};

struct FrameRingResources
{
	id<MTLBuffer> uniformBuffer = nil;
	size_t uniformOffset = 0u;
	id<MTLBuffer> canonicalBuffer = nil;
	size_t canonicalCapacity = 0u;
	size_t canonicalOffset = 0u;
};

} // namespace

struct MetalBackend::Impl
{
	SDL_Window *window = nullptr;
#ifdef SAGE_USE_SDL3
	SDL_MetalView metalView = nullptr;
#endif
	CAMetalLayer *metalLayer = nil;
	id<MTLDevice> device = nil;
	id<MTLCommandQueue> commandQueue = nil;
	id<MTLLibrary> shaderLibrary = nil;
	id<MTLFunction> canonicalVS = nil;
	id<MTLFunction> ffpVS = nil;
	id<MTLFunction> combinerFS = nil;

	id<MTLTexture> whiteTexture = nil;
	id<MTLTexture> mainDepthTexture = nil;
	uint32_t mainDepthW = 0u;
	uint32_t mainDepthH = 0u;
	id<MTLTexture> offscreenDepthTexture = nil;
	uint32_t offscreenDepthW = 0u;
	uint32_t offscreenDepthH = 0u;

	id<MTLBuffer> defaultAttrBuffer = nil;

	dispatch_semaphore_t inFlightSemaphore = nil;
	std::array<FrameRingResources, kFramesInFlight> frameRings = {};
	uint32_t frameIndex = 0u;
	uint64_t currentFrameId = 1u;
	std::shared_ptr<std::atomic<uint64_t>> completedFrameId = std::make_shared<std::atomic<uint64_t>>(0u);

	id<MTLCommandBuffer> currentCommandBuffer = nil;
	id<MTLCommandBuffer> lastSubmittedCommandBuffer = nil;
	id<CAMetalDrawable> currentDrawable = nil;
	id<MTLRenderCommandEncoder> currentEncoder = nil;
	bool frameStarted = false;
	bool onscreenClearedThisFrame = false;
	bool onscreenDepthClearedThisFrame = false;

	bool hasActiveTarget = false;
	RHI::GfxRenderTargetBinding activeTarget = {};
	MTLPixelFormat activeColorFormat = MTLPixelFormatBGRA8Unorm;
	MTLPixelFormat activeDepthFormat = MTLPixelFormatDepth32Float_Stencil8;
	uint32_t targetWidth = 1024u;
	uint32_t targetHeight = 768u;
	uint32_t drawablePixW = 1024u;
	uint32_t drawablePixH = 768u;
	bool drawableSizeInitialized = false;
	RHI::GfxViewport currentViewport = {};
	bool viewportValid = false;

	// Per-encoder cached bindings
	id<MTLRenderPipelineState> boundPipeline = nil;
	PipelineKey lastPipelineKey = {};
	bool hasLastPipelineKey = false;
	id<MTLDepthStencilState> boundDepthStencil = nil;
	DepthStencilKey lastDepthStencilKey = {};
	bool hasLastDepthStencilKey = false;
	MTLCullMode boundCullMode = static_cast<MTLCullMode>(0xff);
	bool cullInitialized = false;
	uint32_t boundStencilRef = 0u;
	bool stencilRefInitialized = false;
	std::array<id<MTLTexture>, 4> boundTextures = {};
	std::array<id<MTLSamplerState>, 4> boundSamplers = {};
	std::array<uint64_t, 4> lastSamplerKeys = {};
	std::array<bool, 4> hasLastSamplerKey = {};
	id<MTLBuffer> boundVertexBuffer = nil;
	uint32_t boundVertexOffset = 0u;
	bool defaultAttrBound = false;
	bool hasLastCombinerUniforms = false;
	RHI::GfxCombinerUniforms lastCombinerUniforms = {};
	bool hasLastVertexBlock = false;
	MetalVertexUniformBlock lastVertexBlock = {};

	RHI::GfxSwapchainDesc swapchain = {};
	RHI::GfxAdapterInfo cachedAdapterInfo = {};
	std::string lastError;
	bool deviceReady = false;

	std::unordered_map<RHI::TextureHandle, MTLTextureResource> textures;
	std::unordered_map<RHI::BufferHandle, MTLBufferResource> buffers;
	std::unordered_map<uint64_t, id<MTLSamplerState>> samplerCache;
	std::unordered_map<PipelineKey, id<MTLRenderPipelineState>, PipelineKeyHash> pipelineCache;
	std::unordered_map<DepthStencilKey, id<MTLDepthStencilState>, DepthStencilKeyHash> depthStencilCache;
	RHI::TextureHandle nextTextureHandle = 1u;
	RHI::BufferHandle nextBufferHandle = 1u;

	void resetEncoderCaches()
	{
		boundPipeline = nil;
		hasLastPipelineKey = false;
		boundDepthStencil = nil;
		hasLastDepthStencilKey = false;
		cullInitialized = false;
		stencilRefInitialized = false;
		boundTextures.fill(nil);
		boundSamplers.fill(nil);
		hasLastSamplerKey.fill(false);
		boundVertexBuffer = nil;
		boundVertexOffset = 0u;
		defaultAttrBound = false;
		hasLastCombinerUniforms = false;
		hasLastVertexBlock = false;
	}

	void endActiveEncoder()
	{
		if (currentEncoder)
		{
			[currentEncoder endEncoding];
			currentEncoder = nil;
		}
		hasActiveTarget = false;
		resetEncoderCaches();
	}

	void refreshDrawableSize()
	{
#ifdef SAGE_USE_SDL3
		if (window)
		{
			int pixW = 0;
			int pixH = 0;
			SDL_GetWindowSizeInPixels(window, &pixW, &pixH);
			if (pixW > 0 && pixH > 0)
			{
				const uint32_t newW = static_cast<uint32_t>(pixW);
				const uint32_t newH = static_cast<uint32_t>(pixH);
				if (!drawableSizeInitialized || newW != drawablePixW || newH != drawablePixH)
				{
					drawablePixW = newW;
					drawablePixH = newH;
					drawableSizeInitialized = true;
					if (metalLayer)
					{
						metalLayer.drawableSize = CGSizeMake(drawablePixW, drawablePixH);
					}
				}
			}
		}
#endif
	}

	id<MTLTexture> createDepthTexture(uint32_t width, uint32_t height)
	{
		MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float_Stencil8
			width:(std::max)(1u, width)
			height:(std::max)(1u, height)
			mipmapped:NO];
		desc.storageMode = MTLStorageModePrivate;
		desc.usage = MTLTextureUsageRenderTarget;
		return [device newTextureWithDescriptor:desc];
	}

	id<MTLTexture> ensureMainDepthTexture(uint32_t width, uint32_t height)
	{
		if (!mainDepthTexture || mainDepthW != width || mainDepthH != height)
		{
			mainDepthTexture = createDepthTexture(width, height);
			mainDepthW = width;
			mainDepthH = height;
		}
		return mainDepthTexture;
	}

	id<MTLTexture> ensureOffscreenDepthTexture(uint32_t width, uint32_t height)
	{
		if (!offscreenDepthTexture || offscreenDepthW != width || offscreenDepthH != height)
		{
			offscreenDepthTexture = createDepthTexture(width, height);
			offscreenDepthW = width;
			offscreenDepthH = height;
		}
		return offscreenDepthTexture;
	}

	id<MTLSamplerState> getOrCreateSampler(const RHI::GfxSamplerState &state, uint64_t &outKey)
	{
		outKey = static_cast<uint64_t>(state.addressU) |
			(static_cast<uint64_t>(state.addressV) << 3) |
			(static_cast<uint64_t>(state.magFilter) << 6) |
			(static_cast<uint64_t>(state.minFilter) << 8) |
			(static_cast<uint64_t>(state.mipFilter) << 10) |
			(static_cast<uint64_t>(state.mipDisable) << 12) |
			(static_cast<uint64_t>(state.anisotropic) << 13) |
			(static_cast<uint64_t>(state.maxMipLevel & 15u) << 14) |
			(static_cast<uint64_t>(state.maxAnisotropy & 31u) << 18);

		const auto it = samplerCache.find(outKey);
		if (it != samplerCache.end())
		{
			return it->second;
		}

		@autoreleasepool
		{
			MTLSamplerDescriptor *desc = [[MTLSamplerDescriptor alloc] init];
			desc.sAddressMode = toMTLAddressMode(state.addressU);
			desc.tAddressMode = toMTLAddressMode(state.addressV);
			desc.rAddressMode = MTLSamplerAddressModeClampToEdge;

			const bool linearMag = state.anisotropic || state.magFilter == RHI::GfxFilterMode::Linear;
			const bool linearMin = state.anisotropic || state.minFilter == RHI::GfxFilterMode::Linear;
			desc.magFilter = linearMag ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
			desc.minFilter = linearMin ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;

			if (state.mipDisable)
			{
				desc.mipFilter = MTLSamplerMipFilterNotMipmapped;
				desc.lodMinClamp = static_cast<float>(state.maxMipLevel);
				desc.lodMaxClamp = static_cast<float>(state.maxMipLevel);
			}
			else
			{
				desc.mipFilter = (state.mipFilter == RHI::GfxFilterMode::Linear)
					? MTLSamplerMipFilterLinear
					: MTLSamplerMipFilterNearest;
				desc.lodMinClamp = static_cast<float>(state.maxMipLevel);
				desc.lodMaxClamp = FLT_MAX;
			}
			desc.maxAnisotropy = state.anisotropic ? std::clamp(static_cast<NSUInteger>(state.maxAnisotropy), NSUInteger{ 1 }, NSUInteger{ 16 }) : 1;

			id<MTLSamplerState> sampler = [device newSamplerStateWithDescriptor:desc];
			if (sampler)
			{
				samplerCache.emplace(outKey, sampler);
			}
			return sampler;
		}
	}

	id<MTLDepthStencilState> getOrCreateDepthStencil(const DepthStencilKey &key)
	{
		const auto it = depthStencilCache.find(key);
		if (it != depthStencilCache.end())
		{
			return it->second;
		}

		@autoreleasepool
		{
			MTLDepthStencilDescriptor *desc = [[MTLDepthStencilDescriptor alloc] init];
			desc.depthCompareFunction = key.depthTestEnable ? toMTLCompareFunc(static_cast<RHI::GfxCompareFunc>(key.depthFunc)) : MTLCompareFunctionAlways;
			desc.depthWriteEnabled = key.depthWriteEnable ? YES : NO;
			if (key.stencilEnable)
			{
				MTLStencilDescriptor *stencil = [[MTLStencilDescriptor alloc] init];
				stencil.stencilCompareFunction = toMTLCompareFunc(static_cast<RHI::GfxCompareFunc>(key.stencilFunc));
				stencil.stencilFailureOperation = toMTLStencilOp(static_cast<RHI::GfxStencilOp>(key.stencilFail));
				stencil.depthFailureOperation = toMTLStencilOp(static_cast<RHI::GfxStencilOp>(key.stencilDepthFail));
				stencil.depthStencilPassOperation = toMTLStencilOp(static_cast<RHI::GfxStencilOp>(key.stencilPass));
				stencil.readMask = key.stencilReadMask;
				stencil.writeMask = key.stencilWriteMask;
				desc.frontFaceStencil = stencil;
				desc.backFaceStencil = stencil;
			}

			id<MTLDepthStencilState> state = [device newDepthStencilStateWithDescriptor:desc];
			if (state)
			{
				depthStencilCache.emplace(key, state);
			}
			return state;
		}
	}

	id<MTLRenderPipelineState> getOrCreatePipeline(const PipelineKey &key)
	{
		const auto it = pipelineCache.find(key);
		if (it != pipelineCache.end())
		{
			return it->second;
		}

		@autoreleasepool
		{
			MTLRenderPipelineDescriptor *desc = [[MTLRenderPipelineDescriptor alloc] init];
			desc.vertexFunction = key.isFfp ? ffpVS : canonicalVS;
			desc.fragmentFunction = combinerFS;

			MTLVertexDescriptor *vdesc = [MTLVertexDescriptor vertexDescriptor];
			if (!key.isFfp)
			{
				const NSUInteger stride = sizeof(RHI::GfxCanonicalVertex);
				vdesc.attributes[0].format = MTLVertexFormatFloat4;
				vdesc.attributes[0].offset = offsetof(RHI::GfxCanonicalVertex, position);
				vdesc.attributes[0].bufferIndex = 0;

				vdesc.attributes[1].format = MTLVertexFormatFloat4;
				vdesc.attributes[1].offset = offsetof(RHI::GfxCanonicalVertex, color);
				vdesc.attributes[1].bufferIndex = 0;

				vdesc.attributes[2].format = MTLVertexFormatFloat2;
				vdesc.attributes[2].offset = offsetof(RHI::GfxCanonicalVertex, uv);
				vdesc.attributes[2].bufferIndex = 0;

				vdesc.attributes[3].format = MTLVertexFormatFloat2;
				vdesc.attributes[3].offset = offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 2;
				vdesc.attributes[3].bufferIndex = 0;

				vdesc.attributes[4].format = MTLVertexFormatFloat2;
				vdesc.attributes[4].offset = offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 4;
				vdesc.attributes[4].bufferIndex = 0;

				vdesc.attributes[5].format = MTLVertexFormatFloat2;
				vdesc.attributes[5].offset = offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 6;
				vdesc.attributes[5].bufferIndex = 0;

				vdesc.attributes[6].format = MTLVertexFormatFloat;
				vdesc.attributes[6].offset = offsetof(RHI::GfxCanonicalVertex, fog);
				vdesc.attributes[6].bufferIndex = 0;

				vdesc.layouts[0].stride = stride;
				vdesc.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
				vdesc.layouts[0].stepRate = 1;
			}
			else
			{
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
					vdesc.attributes[loc].format = toMTLVertexFormat(attr.format);
					vdesc.attributes[loc].offset = attr.offset;
					vdesc.attributes[loc].bufferIndex = 0;
				}

				for (uint32_t loc = 0u; loc < activeLocs.size(); ++loc)
				{
					if (activeLocs[loc])
					{
						continue;
					}
					vdesc.attributes[loc].bufferIndex = 1;
					if (loc == 1u)
					{
						vdesc.attributes[loc].format = MTLVertexFormatFloat3;
						vdesc.attributes[loc].offset = 0;
					}
					else if (loc == 2u)
					{
						vdesc.attributes[loc].format = MTLVertexFormatFloat4;
						vdesc.attributes[loc].offset = 16;
					}
					else
					{
						vdesc.attributes[loc].format = MTLVertexFormatFloat4;
						vdesc.attributes[loc].offset = 32;
					}
				}

				vdesc.layouts[0].stride = key.layout.stride > 0u ? key.layout.stride : 16u;
				vdesc.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
				vdesc.layouts[0].stepRate = 1;

				vdesc.layouts[1].stride = kDefaultAttrBufferSize;
				vdesc.layouts[1].stepFunction = MTLVertexStepFunctionConstant;
				vdesc.layouts[1].stepRate = 0;
			}
			desc.vertexDescriptor = vdesc;

			MTLRenderPipelineColorAttachmentDescriptor *color0 = desc.colorAttachments[0];
			color0.pixelFormat = static_cast<MTLPixelFormat>(key.colorFormat);
			color0.blendingEnabled = key.alphaBlendEnable ? YES : NO;
			if (key.alphaBlendEnable)
			{
				color0.rgbBlendOperation = MTLBlendOperationAdd;
				color0.alphaBlendOperation = MTLBlendOperationAdd;
				color0.sourceRGBBlendFactor = toMTLBlendFactor(static_cast<RHI::GfxBlendFactor>(key.srcBlend));
				color0.sourceAlphaBlendFactor = toMTLBlendFactor(static_cast<RHI::GfxBlendFactor>(key.srcBlend));
				color0.destinationRGBBlendFactor = toMTLBlendFactor(static_cast<RHI::GfxBlendFactor>(key.dstBlend));
				color0.destinationAlphaBlendFactor = toMTLBlendFactor(static_cast<RHI::GfxBlendFactor>(key.dstBlend));
			}
			MTLColorWriteMask writeMask = MTLColorWriteMaskNone;
			if (key.colorWriteMask & RHI::GfxColorWrite_Red)   writeMask |= MTLColorWriteMaskRed;
			if (key.colorWriteMask & RHI::GfxColorWrite_Green) writeMask |= MTLColorWriteMaskGreen;
			if (key.colorWriteMask & RHI::GfxColorWrite_Blue)  writeMask |= MTLColorWriteMaskBlue;
			if (key.colorWriteMask & RHI::GfxColorWrite_Alpha) writeMask |= MTLColorWriteMaskAlpha;
			color0.writeMask = writeMask;

			desc.depthAttachmentPixelFormat = static_cast<MTLPixelFormat>(key.depthFormat);
			desc.stencilAttachmentPixelFormat = static_cast<MTLPixelFormat>(key.depthFormat);

			NSError *error = nil;
			id<MTLRenderPipelineState> pso = [device newRenderPipelineStateWithDescriptor:desc error:&error];
			if (!pso)
			{
				lastError = error
					? std::string("Failed to create Metal render pipeline: ") + [[error localizedDescription] UTF8String]
					: "Failed to create Metal render pipeline";
				fprintf(stderr, "ERROR: MetalBackend - %s\n", lastError.c_str());
				return nil;
			}
			pipelineCache.emplace(key, pso);
			return pso;
		}
	}

	PipelineKey makePipelineKey(
		bool isFfp,
		const RHI::GfxPipelineState &pipeline,
		const RHI::GfxVertexLayout *vertexLayout) const
	{
		PipelineKey key;
		key.isFfp = isFfp;
		key.colorFormat = static_cast<uint32_t>(activeColorFormat);
		key.depthFormat = static_cast<uint32_t>(activeDepthFormat);
		key.alphaBlendEnable = pipeline.alphaBlendEnable;
		key.srcBlend = static_cast<uint8_t>(pipeline.srcBlend);
		key.dstBlend = static_cast<uint8_t>(pipeline.dstBlend);
		key.colorWriteMask = static_cast<uint8_t>(pipeline.colorWriteMask & 0x0fu);
		if (isFfp && vertexLayout)
		{
			key.layout = *vertexLayout;
		}
		return key;
	}

	void bindPipelineForDraw(
		bool isFfp,
		const RHI::GfxPipelineState &pipeline,
		const RHI::GfxVertexLayout *vertexLayout)
	{
		const PipelineKey key = makePipelineKey(isFfp, pipeline, vertexLayout);
		if (hasLastPipelineKey && boundPipeline && key == lastPipelineKey)
		{
			return;
		}
		id<MTLRenderPipelineState> pso = getOrCreatePipeline(key);
		if (pso)
		{
			if (pso != boundPipeline)
			{
				[currentEncoder setRenderPipelineState:pso];
				boundPipeline = pso;
			}
			lastPipelineKey = key;
			hasLastPipelineKey = true;
		}
	}

	bool ensureUniformCapacity(FrameRingResources &ring, size_t bytes, size_t &outOffset)
	{
		const size_t aligned = ((bytes + kUniformAlignment - 1u) / kUniformAlignment) * kUniformAlignment;
		if (ring.uniformOffset + aligned > kUniformRingBytes)
		{
			lastError = "Metal uniform ring buffer exhausted in single frame";
			fprintf(stderr, "ERROR: MetalBackend - %s\n", lastError.c_str());
			return false;
		}
		outOffset = ring.uniformOffset;
		ring.uniformOffset += aligned;
		return true;
	}

	bool ensureCanonicalCapacity(FrameRingResources &ring, size_t bytes, size_t align, size_t &outOffset)
	{
		const size_t start = ((ring.canonicalOffset + align - 1u) / align) * align;
		if (start + bytes > ring.canonicalCapacity)
		{
			const size_t newCap = (std::max)(ring.canonicalCapacity * 2u, start + bytes);
			id<MTLBuffer> bigger = [device newBufferWithLength:newCap options:MTLResourceStorageModeShared];
			if (!bigger)
			{
				return false;
			}
			if (ring.canonicalOffset > 0u)
			{
				std::memcpy([bigger contents], [ring.canonicalBuffer contents], ring.canonicalOffset);
			}
			ring.canonicalBuffer = bigger;
			ring.canonicalCapacity = newCap;
		}
		outOffset = start;
		ring.canonicalOffset = start + bytes;
		return true;
	}

	void applyViewportScaled(const RHI::GfxViewport &viewport)
	{
		currentViewport = viewport;
		viewportValid = true;
		if (!currentEncoder)
		{
			return;
		}

		const uint32_t logicalW = targetWidth ? targetWidth : 1u;
		const uint32_t logicalH = targetHeight ? targetHeight : 1u;
		const uint32_t pixW = (activeTarget.colorTexture != RHI::kInvalidTexture) ? logicalW : (drawablePixW ? drawablePixW : logicalW);
		const uint32_t pixH = (activeTarget.colorTexture != RHI::kInvalidTexture) ? logicalH : (drawablePixH ? drawablePixH : logicalH);

		const double scaleX = static_cast<double>(pixW) / static_cast<double>(logicalW);
		const double scaleY = static_cast<double>(pixH) / static_cast<double>(logicalH);

		double ox = static_cast<double>(viewport.x) * scaleX;
		double oy = static_cast<double>(viewport.y) * scaleY;
		double w = (std::max)(1.0, static_cast<double>(viewport.width) * scaleX);
		double h = (std::max)(1.0, static_cast<double>(viewport.height) * scaleY);

		ox = std::clamp(ox, 0.0, static_cast<double>(pixW));
		oy = std::clamp(oy, 0.0, static_cast<double>(pixH));
		if (ox + w > static_cast<double>(pixW)) w = (std::max)(1.0, static_cast<double>(pixW) - ox);
		if (oy + h > static_cast<double>(pixH)) h = (std::max)(1.0, static_cast<double>(pixH) - oy);

		MTLViewport mtlVP;
		mtlVP.originX = ox;
		mtlVP.originY = oy;
		mtlVP.width = w;
		mtlVP.height = h;
		mtlVP.znear = static_cast<double>(viewport.minZ);
		mtlVP.zfar = static_cast<double>(viewport.maxZ);
		[currentEncoder setViewport:mtlVP];
	}

	void applyCommonDrawState(
		const RHI::GfxPipelineState &pipeline,
		const RHI::GfxDrawBindings &bindings)
	{
		DepthStencilKey dsKey;
		dsKey.depthTestEnable = pipeline.depthTestEnable;
		dsKey.depthWriteEnable = pipeline.depthWriteEnable;
		dsKey.depthFunc = static_cast<uint8_t>(pipeline.depthTestEnable ? pipeline.depthFunc : RHI::GfxCompareFunc::Always);
		dsKey.stencilEnable = pipeline.stencilEnable;
		dsKey.stencilFunc = static_cast<uint8_t>(pipeline.stencilFunc);
		dsKey.stencilFail = static_cast<uint8_t>(pipeline.stencilFail);
		dsKey.stencilDepthFail = static_cast<uint8_t>(pipeline.stencilDepthFail);
		dsKey.stencilPass = static_cast<uint8_t>(pipeline.stencilPass);
		dsKey.stencilReadMask = static_cast<uint8_t>(pipeline.stencilReadMask & 0xffu);
		dsKey.stencilWriteMask = static_cast<uint8_t>(pipeline.stencilWriteMask & 0xffu);

		if (!hasLastDepthStencilKey || !(dsKey == lastDepthStencilKey))
		{
			id<MTLDepthStencilState> dss = getOrCreateDepthStencil(dsKey);
			if (dss)
			{
				if (dss != boundDepthStencil)
				{
					[currentEncoder setDepthStencilState:dss];
					boundDepthStencil = dss;
				}
				lastDepthStencilKey = dsKey;
				hasLastDepthStencilKey = true;
			}
		}

		MTLCullMode cull = MTLCullModeNone;
		if (pipeline.cullMode == RHI::GfxCullMode::Front)
		{
			cull = MTLCullModeFront;
		}
		else if (pipeline.cullMode == RHI::GfxCullMode::Back)
		{
			cull = MTLCullModeBack;
		}
		if (!cullInitialized || cull != boundCullMode)
		{
			if (!cullInitialized)
			{
				[currentEncoder setFrontFacingWinding:MTLWindingClockwise];
			}
			[currentEncoder setCullMode:cull];
			boundCullMode = cull;
			cullInitialized = true;
		}

		if (pipeline.stencilEnable)
		{
			const uint32_t ref = pipeline.stencilRef & 0xffu;
			if (!stencilRefInitialized || ref != boundStencilRef)
			{
				[currentEncoder setStencilReferenceValue:ref];
				boundStencilRef = ref;
				stencilRefInitialized = true;
			}
		}

		for (uint32_t stage = 0u; stage < 4u; ++stage)
		{
			id<MTLTexture> tex = whiteTexture;
			if (bindings.textures[stage] != RHI::kInvalidTexture)
			{
				const auto it = textures.find(bindings.textures[stage]);
				if (it != textures.end() && it->second.texture)
				{
					tex = it->second.texture;
				}
			}
			if (tex != boundTextures[stage])
			{
				[currentEncoder setFragmentTexture:tex atIndex:stage];
				boundTextures[stage] = tex;
			}

			const RHI::GfxSamplerState &sState = bindings.samplers[stage];
			const uint64_t sKey = static_cast<uint64_t>(sState.addressU) |
				(static_cast<uint64_t>(sState.addressV) << 3) |
				(static_cast<uint64_t>(sState.magFilter) << 6) |
				(static_cast<uint64_t>(sState.minFilter) << 8) |
				(static_cast<uint64_t>(sState.mipFilter) << 10) |
				(static_cast<uint64_t>(sState.mipDisable) << 12) |
				(static_cast<uint64_t>(sState.anisotropic) << 13) |
				(static_cast<uint64_t>(sState.maxMipLevel & 15u) << 14) |
				(static_cast<uint64_t>(sState.maxAnisotropy & 31u) << 18);

			if (!hasLastSamplerKey[stage] || sKey != lastSamplerKeys[stage])
			{
				uint64_t resolvedKey = 0u;
				id<MTLSamplerState> samp = getOrCreateSampler(sState, resolvedKey);
				if (samp)
				{
					if (samp != boundSamplers[stage])
					{
						[currentEncoder setFragmentSamplerState:samp atIndex:stage];
						boundSamplers[stage] = samp;
					}
					lastSamplerKeys[stage] = sKey;
					hasLastSamplerKey[stage] = true;
				}
			}
		}

		if (!hasLastCombinerUniforms ||
			std::memcmp(&bindings.uniforms, &lastCombinerUniforms, sizeof(bindings.uniforms)) != 0)
		{
			FrameRingResources &ring = frameRings[frameIndex];
			size_t offset = 0u;
			if (ensureUniformCapacity(ring, sizeof(RHI::GfxCombinerUniforms), offset))
			{
				std::memcpy(static_cast<uint8_t *>([ring.uniformBuffer contents]) + offset,
					&bindings.uniforms, sizeof(RHI::GfxCombinerUniforms));
				[currentEncoder setFragmentBuffer:ring.uniformBuffer offset:offset atIndex:0];
				lastCombinerUniforms = bindings.uniforms;
				hasLastCombinerUniforms = true;
			}
		}
	}
};

bool probeMetalDevice(char *reasonBuffer, size_t reasonSize)
{
	@autoreleasepool
	{
		id<MTLDevice> dev = selectBestMetalDevice();
		if (!dev)
		{
			if (reasonBuffer && reasonSize > 0u)
			{
				std::snprintf(reasonBuffer, reasonSize, "No Metal-capable GPU device found");
			}
			return false;
		}
		if (reasonBuffer && reasonSize > 0u)
		{
			reasonBuffer[0] = '\0';
		}
		return true;
	}
}

MetalBackend::MetalBackend() :
	m_impl(std::make_unique<Impl>())
{
}

MetalBackend::~MetalBackend()
{
	destroyDevice();
}

const std::string &MetalBackend::lastError() const
{
	return m_impl->lastError;
}

bool MetalBackend::initializeAdapter()
{
	@autoreleasepool
	{
		m_impl->device = selectBestMetalDevice();
		if (!m_impl->device)
		{
			m_impl->lastError = "Failed to acquire a Metal device";
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			return false;
		}

		RHI::GfxAdapterInfo &info = m_impl->cachedAdapterInfo;
		info = {};
		info.driverName = "Metal";
		info.description = m_impl->device.name ? [m_impl->device.name UTF8String] : "Apple Metal GPU";
		info.whqlLevel = 1u;
		info.maxTextureSize = 16384u;
		info.maxAnisotropy = 16u;
		const uint64_t workingSet = static_cast<uint64_t>(m_impl->device.recommendedMaxWorkingSetSize);
		info.availableTextureMem = workingSet > 0ull
			? static_cast<uint32_t>((std::min)(workingSet, uint64_t{ 2147483647ull }))
			: (256u * 1024u * 1024u);
		info.supportsBCCompression = true;
		info.supportsMSAA4x = false;
		info.supportsGpuFixedFunction = true;
		info.defaultDisplayMode = { 1024u, 768u, 60u };

#ifdef SAGE_USE_SDL3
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
#endif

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
	}
}

RHI::GfxAdapterInfo MetalBackend::queryAdapterInfo() const
{
	return m_impl->cachedAdapterInfo;
}

bool MetalBackend::createDevice(const RHI::GfxSwapchainDesc &desc)
{
	@autoreleasepool
	{
		destroyDevice();
		m_impl->lastError.clear();
		m_impl->swapchain = desc;
		if (!m_impl->swapchain.width) m_impl->swapchain.width = 1024u;
		if (!m_impl->swapchain.height) m_impl->swapchain.height = 768u;

		if (!m_impl->device && !initializeAdapter())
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
			m_impl->lastError = "No active SDL_Window available for Metal layer creation";
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			return false;
		}

		m_impl->metalView = SDL_Metal_CreateView(m_impl->window);
		if (!m_impl->metalView)
		{
			m_impl->lastError = std::string("SDL_Metal_CreateView failed: ") + SDL_GetError();
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			return false;
		}

		m_impl->metalLayer = (__bridge CAMetalLayer *)SDL_Metal_GetLayer(m_impl->metalView);
		if (!m_impl->metalLayer)
		{
			m_impl->lastError = "SDL_Metal_GetLayer returned null CAMetalLayer";
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			destroyDevice();
			return false;
		}

		m_impl->metalLayer.device = m_impl->device;
		m_impl->metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
		m_impl->metalLayer.framebufferOnly = YES;
		m_impl->metalLayer.displaySyncEnabled = NO;
		m_impl->drawablePixW = m_impl->swapchain.width;
		m_impl->drawablePixH = m_impl->swapchain.height;
		m_impl->drawableSizeInitialized = false;
		m_impl->currentFrameId = 1u;
		m_impl->completedFrameId = std::make_shared<std::atomic<uint64_t>>(0u);
		m_impl->refreshDrawableSize();

		m_impl->commandQueue = [m_impl->device newCommandQueue];
		if (!m_impl->commandQueue)
		{
			m_impl->lastError = "Failed to create MTLCommandQueue";
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			destroyDevice();
			return false;
		}

		NSString *mslSource = [NSString stringWithUTF8String:getMetalShaderSource()];
		NSError *shaderErr = nil;
		m_impl->shaderLibrary = [m_impl->device newLibraryWithSource:mslSource options:nil error:&shaderErr];
		if (!m_impl->shaderLibrary)
		{
			m_impl->lastError = shaderErr
				? std::string("Metal shader compilation failed: ") + [[shaderErr localizedDescription] UTF8String]
				: "Metal shader compilation failed";
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			destroyDevice();
			return false;
		}

		m_impl->canonicalVS = [m_impl->shaderLibrary newFunctionWithName:@"canonical_vs"];
		m_impl->ffpVS = [m_impl->shaderLibrary newFunctionWithName:@"ffp_vs"];
		m_impl->combinerFS = [m_impl->shaderLibrary newFunctionWithName:@"combiner_fs"];
		if (!m_impl->canonicalVS || !m_impl->ffpVS || !m_impl->combinerFS)
		{
			m_impl->lastError = "Missing expected Metal shader entry points";
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			destroyDevice();
			return false;
		}

		MTLTextureDescriptor *whiteDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
			width:1
			height:1
			mipmapped:NO];
		whiteDesc.storageMode = MTLStorageModeShared;
		whiteDesc.usage = MTLTextureUsageShaderRead;
		m_impl->whiteTexture = [m_impl->device newTextureWithDescriptor:whiteDesc];
		const uint8_t white[4] = { 255, 255, 255, 255 };
		[m_impl->whiteTexture replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:white bytesPerRow:4];

		const float defaultAttrs[12] = {
			0.0f, 0.0f, 1.0f, 0.0f, // offset 0: normal
			1.0f, 1.0f, 1.0f, 1.0f, // offset 16: diffuse
			0.0f, 0.0f, 0.0f, 1.0f  // offset 32: specular / uvs / zero
		};
		m_impl->defaultAttrBuffer = [m_impl->device newBufferWithBytes:defaultAttrs
			length:kDefaultAttrBufferSize
			options:MTLResourceStorageModeShared];

		m_impl->inFlightSemaphore = dispatch_semaphore_create(kFramesInFlight);
		for (uint32_t i = 0u; i < kFramesInFlight; ++i)
		{
			m_impl->frameRings[i].uniformBuffer = [m_impl->device newBufferWithLength:kUniformRingBytes
				options:MTLResourceStorageModeShared];
			m_impl->frameRings[i].uniformOffset = 0u;
			m_impl->frameRings[i].canonicalBuffer = [m_impl->device newBufferWithLength:kCanonicalRingBytes
				options:MTLResourceStorageModeShared];
			m_impl->frameRings[i].canonicalCapacity = kCanonicalRingBytes;
			m_impl->frameRings[i].canonicalOffset = 0u;
			if (!m_impl->frameRings[i].uniformBuffer || !m_impl->frameRings[i].canonicalBuffer)
			{
				m_impl->lastError = "Failed to allocate Metal per-frame ring buffers";
				fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
				destroyDevice();
				return false;
			}
		}

		m_impl->ensureMainDepthTexture(m_impl->drawablePixW, m_impl->drawablePixH);
		m_impl->targetWidth = m_impl->swapchain.width;
		m_impl->targetHeight = m_impl->swapchain.height;
		m_impl->currentViewport = { 0u, 0u, m_impl->targetWidth, m_impl->targetHeight, 0.0f, 1.0f };
		m_impl->viewportValid = false;
		m_impl->frameIndex = 0u;
		m_impl->frameStarted = false;
		m_impl->deviceReady = true;

		fprintf(stderr, "INFO: Native Metal backend initialized (Device: %s, Drawable: %ux%u)\n",
			m_impl->cachedAdapterInfo.description.c_str(),
			m_impl->drawablePixW,
			m_impl->drawablePixH);
		return true;
#else
		m_impl->lastError = "MetalBackend requires SAGE_USE_SDL3=ON";
		return false;
#endif
	}
}

void MetalBackend::destroyDevice()
{
	@autoreleasepool
	{
		m_impl->endActiveEncoder();

		if (m_impl->currentCommandBuffer)
		{
			[m_impl->currentCommandBuffer commit];
			[m_impl->currentCommandBuffer waitUntilCompleted];
			m_impl->currentCommandBuffer = nil;
			if (m_impl->inFlightSemaphore)
			{
				dispatch_semaphore_signal(m_impl->inFlightSemaphore);
			}
		}
		else if (m_impl->lastSubmittedCommandBuffer)
		{
			[m_impl->lastSubmittedCommandBuffer waitUntilCompleted];
		}
		m_impl->lastSubmittedCommandBuffer = nil;
		m_impl->currentDrawable = nil;
		m_impl->frameStarted = false;

		if (m_impl->inFlightSemaphore)
		{
			for (uint32_t i = 0u; i < kFramesInFlight; ++i)
			{
				dispatch_semaphore_wait(m_impl->inFlightSemaphore, DISPATCH_TIME_FOREVER);
			}
			for (uint32_t i = 0u; i < kFramesInFlight; ++i)
			{
				dispatch_semaphore_signal(m_impl->inFlightSemaphore);
			}
		}

		m_impl->textures.clear();
		m_impl->buffers.clear();
		m_impl->samplerCache.clear();
		m_impl->pipelineCache.clear();
		m_impl->depthStencilCache.clear();

		for (auto &ring : m_impl->frameRings)
		{
			ring = {};
		}
		m_impl->defaultAttrBuffer = nil;
		m_impl->offscreenDepthTexture = nil;
		m_impl->offscreenDepthW = 0u;
		m_impl->offscreenDepthH = 0u;
		m_impl->mainDepthTexture = nil;
		m_impl->mainDepthW = 0u;
		m_impl->mainDepthH = 0u;
		m_impl->whiteTexture = nil;
		m_impl->combinerFS = nil;
		m_impl->ffpVS = nil;
		m_impl->canonicalVS = nil;
		m_impl->shaderLibrary = nil;
		m_impl->commandQueue = nil;
		m_impl->inFlightSemaphore = nil;
		m_impl->metalLayer = nil;

#ifdef SAGE_USE_SDL3
		if (m_impl->metalView)
		{
			SDL_Metal_DestroyView(m_impl->metalView);
			m_impl->metalView = nullptr;
		}
#endif
		m_impl->window = nullptr;
		m_impl->drawableSizeInitialized = false;
		m_impl->deviceReady = false;
	}
}

bool MetalBackend::resetDevice(const RHI::GfxSwapchainDesc &desc)
{
	@autoreleasepool
	{
		if (!m_impl->deviceReady)
		{
			return false;
		}

		m_impl->endActiveEncoder();
		if (m_impl->currentCommandBuffer)
		{
			[m_impl->currentCommandBuffer commit];
			[m_impl->currentCommandBuffer waitUntilCompleted];
			m_impl->currentCommandBuffer = nil;
			if (m_impl->inFlightSemaphore)
			{
				dispatch_semaphore_signal(m_impl->inFlightSemaphore);
			}
			m_impl->frameStarted = false;
		}
		else if (m_impl->lastSubmittedCommandBuffer)
		{
			[m_impl->lastSubmittedCommandBuffer waitUntilCompleted];
		}
		m_impl->lastSubmittedCommandBuffer = nil;
		m_impl->currentDrawable = nil;

		m_impl->swapchain = desc;
		if (!m_impl->swapchain.width) m_impl->swapchain.width = 1024u;
		if (!m_impl->swapchain.height) m_impl->swapchain.height = 768u;
		m_impl->targetWidth = m_impl->swapchain.width;
		m_impl->targetHeight = m_impl->swapchain.height;
		m_impl->refreshDrawableSize();
		m_impl->ensureMainDepthTexture(m_impl->drawablePixW, m_impl->drawablePixH);
		m_impl->currentViewport = { 0u, 0u, m_impl->targetWidth, m_impl->targetHeight, 0.0f, 1.0f };
		m_impl->viewportValid = false;
		return true;
	}
}

RHI::TextureHandle MetalBackend::createTexture(const RHI::GfxTextureDesc &desc)
{
	@autoreleasepool
	{
		if (!m_impl->deviceReady || !desc.width || !desc.height)
		{
			return RHI::kInvalidTexture;
		}

		const bool isDepth = (desc.usage & RHI::GfxTextureUsage_DepthStencil) != 0 ||
			desc.format == RHI::GfxPixelFormat::Depth24Stencil8;
		const MTLPixelFormat mtlFmt = isDepth
			? MTLPixelFormatDepth32Float_Stencil8
			: toMTLPixelFormat(desc.format);
		if (mtlFmt == MTLPixelFormatInvalid)
		{
			return RHI::kInvalidTexture;
		}

		const uint32_t mipLevels = (std::max)(1u, desc.mipLevels);
		MTLTextureDescriptor *texDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:mtlFmt
			width:desc.width
			height:desc.height
			mipmapped:(mipLevels > 1u ? YES : NO)];
		texDesc.mipmapLevelCount = mipLevels;
		texDesc.storageMode = isDepth ? MTLStorageModePrivate : MTLStorageModeShared;

		MTLTextureUsage usage = 0u;
		if (desc.usage & RHI::GfxTextureUsage_Sampled)
		{
			usage |= MTLTextureUsageShaderRead;
		}
		if (isDepth || ((desc.usage & RHI::GfxTextureUsage_RenderTarget) && !isCompressedFormat(desc.format)))
		{
			usage |= MTLTextureUsageRenderTarget;
		}
		if (!usage)
		{
			usage = MTLTextureUsageShaderRead;
		}
		texDesc.usage = usage;

		id<MTLTexture> tex = [m_impl->device newTextureWithDescriptor:texDesc];
		if (!tex)
		{
			return RHI::kInvalidTexture;
		}

		const RHI::TextureHandle handle = m_impl->nextTextureHandle++;
		MTLTextureResource res;
		res.texture = tex;
		res.desc = desc;
		res.desc.mipLevels = mipLevels;
		res.mtlFormat = mtlFmt;
		m_impl->textures.emplace(handle, res);
		return handle;
	}
}

void MetalBackend::destroyTexture(RHI::TextureHandle handle)
{
	@autoreleasepool
	{
		const auto it = m_impl->textures.find(handle);
		if (it == m_impl->textures.end())
		{
			return;
		}
		if (m_impl->hasActiveTarget &&
			(m_impl->activeTarget.colorTexture == handle || m_impl->activeTarget.depthTexture == handle))
		{
			m_impl->endActiveEncoder();
		}
		for (size_t i = 0u; i < m_impl->boundTextures.size(); ++i)
		{
			if (m_impl->boundTextures[i] == it->second.texture)
			{
				m_impl->boundTextures[i] = nil;
			}
		}
		m_impl->textures.erase(it);
	}
}

bool MetalBackend::uploadTextureMip(
	RHI::TextureHandle handle,
	uint32_t mipLevel,
	uint32_t width,
	uint32_t height,
	const uint8_t *data,
	uint32_t rowPitch,
	uint32_t rowCount)
{
	@autoreleasepool
	{
		const auto it = m_impl->textures.find(handle);
		if (it == m_impl->textures.end() || !it->second.texture || !data || !width || !height || !rowCount)
		{
			return false;
		}
		if (mipLevel >= it->second.desc.mipLevels)
		{
			return false;
		}

		// Metal replaceRegion expects height to match texture mip extent and bytesPerRow aligned cleanly.
		[it->second.texture replaceRegion:MTLRegionMake2D(0, 0, width, height)
			mipmapLevel:mipLevel
			withBytes:data
			bytesPerRow:rowPitch];
		return true;
	}
}

RHI::BufferHandle MetalBackend::createBuffer(const RHI::GfxBufferDesc &desc)
{
	@autoreleasepool
	{
		if (!m_impl->deviceReady || !desc.sizeBytes)
		{
			return RHI::kInvalidBuffer;
		}
		id<MTLBuffer> buf = [m_impl->device newBufferWithLength:desc.sizeBytes options:MTLResourceStorageModeShared];
		if (!buf)
		{
			return RHI::kInvalidBuffer;
		}
		const RHI::BufferHandle handle = m_impl->nextBufferHandle++;
		MTLBufferResource res;
		res.buffer = buf;
		res.desc = desc;
		res.pool.push_back(PooledBuffer{ buf, 0u });
		res.activePoolIndex = 0u;
		m_impl->buffers.emplace(handle, std::move(res));
		return handle;
	}
}

void MetalBackend::destroyBuffer(RHI::BufferHandle handle)
{
	@autoreleasepool
	{
		const auto it = m_impl->buffers.find(handle);
		if (it == m_impl->buffers.end())
		{
			return;
		}
		for (const PooledBuffer &entry : it->second.pool)
		{
			if (m_impl->boundVertexBuffer == entry.buffer)
			{
				m_impl->boundVertexBuffer = nil;
				break;
			}
		}
		m_impl->buffers.erase(it);
	}
}

bool MetalBackend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	const auto it = m_impl->buffers.find(handle);
	if (it == m_impl->buffers.end() || !it->second.buffer || !data || !sizeBytes)
	{
		return false;
	}
	MTLBufferResource &res = it->second;
	if (static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
	{
		return false;
	}

	if (mode == RHI::GfxBufferUpdateMode::Discard)
	{
		const uint64_t done = m_impl->completedFrameId->load(std::memory_order_acquire);
		size_t chosenIdx = res.pool.size();
		for (size_t i = 0u; i < res.pool.size(); ++i)
		{
			if (res.pool[i].lastUsedFrame <= done)
			{
				chosenIdx = i;
				break;
			}
		}

		id<MTLBuffer> chosen = nil;
		if (chosenIdx < res.pool.size())
		{
			chosen = res.pool[chosenIdx].buffer;
		}
		else
		{
			@autoreleasepool
			{
				chosen = [m_impl->device newBufferWithLength:res.desc.sizeBytes options:MTLResourceStorageModeShared];
			}
			if (!chosen)
			{
				return false;
			}
			res.pool.push_back(PooledBuffer{ chosen, 0u });
			chosenIdx = res.pool.size() - 1u;
		}

		std::memcpy(static_cast<uint8_t *>([chosen contents]) + offsetBytes, data, sizeBytes);
		res.pool[chosenIdx].lastUsedFrame = m_impl->currentFrameId;
		if (chosen != res.buffer && m_impl->boundVertexBuffer == res.buffer)
		{
			m_impl->boundVertexBuffer = nil;
		}
		res.buffer = chosen;
		res.activePoolIndex = chosenIdx;
		return true;
	}

	std::memcpy(static_cast<uint8_t *>([res.buffer contents]) + offsetBytes, data, sizeBytes);
	if (res.activePoolIndex < res.pool.size())
	{
		res.pool[res.activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
	}
	return true;
}

bool MetalBackend::beginPass(
	const RHI::GfxRenderTargetBinding &target,
	const RHI::GfxViewport &viewport,
	const RHI::GfxClearParams &clear)
{
	if (!m_impl->deviceReady)
	{
		return false;
	}

	if (m_impl->frameStarted && m_impl->hasActiveTarget && clear.flags == RHI::GfxClear_None && m_impl->currentEncoder)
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

	@autoreleasepool
	{
		if (!m_impl->frameStarted)
		{
			dispatch_semaphore_wait(m_impl->inFlightSemaphore, DISPATCH_TIME_FOREVER);
			FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
			ring.uniformOffset = 0u;
			ring.canonicalOffset = 0u;
			m_impl->currentCommandBuffer = [m_impl->commandQueue commandBuffer];
			if (!m_impl->currentCommandBuffer)
			{
				dispatch_semaphore_signal(m_impl->inFlightSemaphore);
				m_impl->lastError = "Failed to allocate MTLCommandBuffer";
				return false;
			}
			m_impl->frameStarted = true;
			m_impl->onscreenClearedThisFrame = false;
			m_impl->onscreenDepthClearedThisFrame = false;
			m_impl->hasActiveTarget = false;
			m_impl->viewportValid = false;
		}

		const bool sameTarget = m_impl->hasActiveTarget &&
			target.colorTexture == m_impl->activeTarget.colorTexture &&
			target.colorMipLevel == m_impl->activeTarget.colorMipLevel &&
			target.depthTexture == m_impl->activeTarget.depthTexture &&
			target.depthMipLevel == m_impl->activeTarget.depthMipLevel &&
			target.useDefaultDepth == m_impl->activeTarget.useDefaultDepth;

		if (sameTarget && clear.flags == RHI::GfxClear_None && m_impl->currentEncoder)
		{
			if (!m_impl->viewportValid || !viewportsEqual(viewport, m_impl->currentViewport))
			{
				m_impl->applyViewportScaled(viewport);
			}
			return true;
		}

		m_impl->endActiveEncoder();

		MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
		id<MTLTexture> colorTex = nil;
		uint32_t colorLevel = 0u;
		id<MTLTexture> depthTex = nil;
		uint32_t depthLevel = 0u;

		const bool isOffscreen = (target.colorTexture != RHI::kInvalidTexture);
		if (isOffscreen)
		{
			const auto colorIt = m_impl->textures.find(target.colorTexture);
			if (colorIt == m_impl->textures.end() || !colorIt->second.texture)
			{
				return false;
			}
			colorTex = colorIt->second.texture;
			colorLevel = target.colorMipLevel;
			m_impl->activeColorFormat = colorIt->second.mtlFormat;
			m_impl->targetWidth = (std::max)(1u, colorIt->second.desc.width >> colorLevel);
			m_impl->targetHeight = (std::max)(1u, colorIt->second.desc.height >> colorLevel);

			if (target.depthTexture != RHI::kInvalidTexture)
			{
				const auto depthIt = m_impl->textures.find(target.depthTexture);
				if (depthIt != m_impl->textures.end() && depthIt->second.texture)
				{
					depthTex = depthIt->second.texture;
					depthLevel = target.depthMipLevel;
				}
			}
			if (!depthTex)
			{
				depthTex = m_impl->ensureOffscreenDepthTexture(m_impl->targetWidth, m_impl->targetHeight);
				depthLevel = 0u;
			}
			m_impl->activeDepthFormat = depthTex ? MTLPixelFormatDepth32Float_Stencil8 : MTLPixelFormatInvalid;
		}
		else
		{
			if (!m_impl->currentDrawable)
			{
				m_impl->refreshDrawableSize();
				m_impl->currentDrawable = [m_impl->metalLayer nextDrawable];
				if (!m_impl->currentDrawable)
				{
					return false;
				}
			}
			colorTex = m_impl->currentDrawable.texture;
			colorLevel = 0u;
			m_impl->activeColorFormat = m_impl->metalLayer.pixelFormat;
			m_impl->targetWidth = m_impl->swapchain.width ? m_impl->swapchain.width : 1024u;
			m_impl->targetHeight = m_impl->swapchain.height ? m_impl->swapchain.height : 768u;

			const uint32_t pixW = static_cast<uint32_t>(colorTex.width);
			const uint32_t pixH = static_cast<uint32_t>(colorTex.height);
			m_impl->drawablePixW = pixW;
			m_impl->drawablePixH = pixH;
			if (target.depthTexture != RHI::kInvalidTexture)
			{
				const auto depthIt = m_impl->textures.find(target.depthTexture);
				if (depthIt != m_impl->textures.end() && depthIt->second.texture &&
					depthIt->second.texture.width == pixW && depthIt->second.texture.height == pixH)
				{
					depthTex = depthIt->second.texture;
					depthLevel = target.depthMipLevel;
				}
			}
			if (!depthTex)
			{
				depthTex = m_impl->ensureMainDepthTexture(pixW, pixH);
				depthLevel = 0u;
			}
			m_impl->activeDepthFormat = depthTex ? MTLPixelFormatDepth32Float_Stencil8 : MTLPixelFormatInvalid;
		}

		rpd.colorAttachments[0].texture = colorTex;
		rpd.colorAttachments[0].level = colorLevel;
		rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
		if (clear.flags & RHI::GfxClear_Color)
		{
			rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
			rpd.colorAttachments[0].clearColor = MTLClearColorMake(clear.color[0], clear.color[1], clear.color[2], clear.color[3]);
			if (!isOffscreen) m_impl->onscreenClearedThisFrame = true;
		}
		else if (!isOffscreen && !m_impl->onscreenClearedThisFrame)
		{
			rpd.colorAttachments[0].loadAction = MTLLoadActionClear;
			rpd.colorAttachments[0].clearColor = MTLClearColorMake(0.0, 0.0, 0.0, 1.0);
			m_impl->onscreenClearedThisFrame = true;
		}
		else
		{
			rpd.colorAttachments[0].loadAction = MTLLoadActionLoad;
		}

		if (depthTex)
		{
			rpd.depthAttachment.texture = depthTex;
			rpd.depthAttachment.level = depthLevel;
			rpd.depthAttachment.storeAction = MTLStoreActionStore;
			if (clear.flags & RHI::GfxClear_Depth)
			{
				rpd.depthAttachment.loadAction = MTLLoadActionClear;
				rpd.depthAttachment.clearDepth = static_cast<double>(clear.depth);
				if (!isOffscreen) m_impl->onscreenDepthClearedThisFrame = true;
			}
			else if (!isOffscreen && !m_impl->onscreenDepthClearedThisFrame)
			{
				rpd.depthAttachment.loadAction = MTLLoadActionClear;
				rpd.depthAttachment.clearDepth = 1.0;
				m_impl->onscreenDepthClearedThisFrame = true;
			}
			else
			{
				rpd.depthAttachment.loadAction = MTLLoadActionLoad;
			}

			rpd.stencilAttachment.texture = depthTex;
			rpd.stencilAttachment.level = depthLevel;
			rpd.stencilAttachment.storeAction = MTLStoreActionStore;
			if (clear.flags & RHI::GfxClear_Stencil)
			{
				rpd.stencilAttachment.loadAction = MTLLoadActionClear;
				rpd.stencilAttachment.clearStencil = clear.stencil;
			}
			else if (!isOffscreen && !m_impl->onscreenDepthClearedThisFrame)
			{
				rpd.stencilAttachment.loadAction = MTLLoadActionClear;
				rpd.stencilAttachment.clearStencil = 0u;
			}
			else
			{
				rpd.stencilAttachment.loadAction = MTLLoadActionLoad;
			}
		}

		m_impl->currentEncoder = [m_impl->currentCommandBuffer renderCommandEncoderWithDescriptor:rpd];
		if (!m_impl->currentEncoder)
		{
			return false;
		}

		m_impl->hasActiveTarget = true;
		m_impl->activeTarget = target;
		m_impl->resetEncoderCaches();
		m_impl->applyViewportScaled(viewport);
		return true;
	}
}

void MetalBackend::endPass()
{
	@autoreleasepool
	{
		m_impl->endActiveEncoder();
	}
}

void MetalBackend::setViewport(const RHI::GfxViewport &viewport)
{
	if (!m_impl->deviceReady)
	{
		return;
	}
	m_impl->applyViewportScaled(viewport);
}

bool MetalBackend::drawVertices(
	const RHI::GfxPipelineState &pipeline,
	const RHI::GfxDrawBindings &bindings,
	const RHI::GfxCanonicalVertex *vertices,
	uint32_t vertexCount,
	const uint32_t *indices,
	uint32_t indexCount)
{
	if (!m_impl->deviceReady || !m_impl->currentEncoder || !vertices || !vertexCount)
	{
		return false;
	}

	m_impl->bindPipelineForDraw(false, pipeline, nullptr);
	if (!m_impl->boundPipeline)
	{
		return false;
	}

	m_impl->applyCommonDrawState(pipeline, bindings);

	FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
	const size_t vertexBytes = static_cast<size_t>(vertexCount) * sizeof(RHI::GfxCanonicalVertex);
	size_t vertexOffset = 0u;
	if (!m_impl->ensureCanonicalCapacity(ring, vertexBytes, 16u, vertexOffset))
	{
		return false;
	}
	std::memcpy(static_cast<uint8_t *>([ring.canonicalBuffer contents]) + vertexOffset, vertices, vertexBytes);

	[m_impl->currentEncoder setVertexBuffer:ring.canonicalBuffer offset:vertexOffset atIndex:0];
	m_impl->boundVertexBuffer = ring.canonicalBuffer;
	m_impl->boundVertexOffset = static_cast<uint32_t>(vertexOffset);

	const MTLPrimitiveType prim = toMTLPrimitiveType(pipeline.topology);
	if (indices && indexCount)
	{
		const size_t indexBytes = static_cast<size_t>(indexCount) * sizeof(uint32_t);
		size_t indexOffset = 0u;
		if (!m_impl->ensureCanonicalCapacity(ring, indexBytes, 4u, indexOffset))
		{
			return false;
		}
		std::memcpy(static_cast<uint8_t *>([ring.canonicalBuffer contents]) + indexOffset, indices, indexBytes);
		[m_impl->currentEncoder drawIndexedPrimitives:prim
			indexCount:indexCount
			indexType:MTLIndexTypeUInt32
			indexBuffer:ring.canonicalBuffer
			indexBufferOffset:indexOffset];
	}
	else
	{
		[m_impl->currentEncoder drawPrimitives:prim vertexStart:0 vertexCount:vertexCount];
	}

	return true;
}

bool MetalBackend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw)
{
	if (!m_impl->deviceReady || !m_impl->currentEncoder || draw.vertexBuffer == RHI::kInvalidBuffer)
	{
		return false;
	}

	auto vbIt = m_impl->buffers.find(draw.vertexBuffer);
	if (vbIt == m_impl->buffers.end() || !vbIt->second.buffer)
	{
		return false;
	}

	const bool indexed = (draw.indexBuffer != RHI::kInvalidBuffer && draw.indexCount > 0u);
	id<MTLBuffer> indexBuffer = nil;
	if (indexed)
	{
		auto ibIt = m_impl->buffers.find(draw.indexBuffer);
		if (ibIt == m_impl->buffers.end() || !ibIt->second.buffer)
		{
			return false;
		}
		indexBuffer = ibIt->second.buffer;
		if (ibIt->second.activePoolIndex < ibIt->second.pool.size())
		{
			ibIt->second.pool[ibIt->second.activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
		}
	}

	m_impl->bindPipelineForDraw(true, draw.pipeline, &draw.vertexLayout);
	if (!m_impl->boundPipeline)
	{
		return false;
	}

	m_impl->applyCommonDrawState(draw.pipeline, draw.bindings);

	const uint32_t fvfFlags = fvfFlagsFromLayout(draw.vertexLayout);
	const MetalVertexUniformBlock vsBlock = packMetalVertexUniformBlock(draw.vertexUniforms, fvfFlags);
	if (!m_impl->hasLastVertexBlock || std::memcmp(&vsBlock, &m_impl->lastVertexBlock, sizeof(vsBlock)) != 0)
	{
		FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
		size_t uboOffset = 0u;
		if (!m_impl->ensureUniformCapacity(ring, sizeof(MetalVertexUniformBlock), uboOffset))
		{
			return false;
		}
		std::memcpy(static_cast<uint8_t *>([ring.uniformBuffer contents]) + uboOffset,
			&vsBlock, sizeof(MetalVertexUniformBlock));
		[m_impl->currentEncoder setVertexBuffer:ring.uniformBuffer offset:uboOffset atIndex:2];
		m_impl->lastVertexBlock = vsBlock;
		m_impl->hasLastVertexBlock = true;
	}

	if (!m_impl->defaultAttrBound)
	{
		[m_impl->currentEncoder setVertexBuffer:m_impl->defaultAttrBuffer offset:0 atIndex:1];
		m_impl->defaultAttrBound = true;
	}

	if (vbIt->second.activePoolIndex < vbIt->second.pool.size())
	{
		vbIt->second.pool[vbIt->second.activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
	}
	id<MTLBuffer> vb = vbIt->second.buffer;
	if (m_impl->boundVertexBuffer != vb || m_impl->boundVertexOffset != draw.vertexOffsetBytes)
	{
		[m_impl->currentEncoder setVertexBuffer:vb offset:draw.vertexOffsetBytes atIndex:0];
		m_impl->boundVertexBuffer = vb;
		m_impl->boundVertexOffset = draw.vertexOffsetBytes;
	}

	const MTLPrimitiveType prim = toMTLPrimitiveType(draw.pipeline.topology);
	if (indexed)
	{
		const MTLIndexType idxType = (draw.indexFormat == RHI::GfxIndexFormat::UInt32)
			? MTLIndexTypeUInt32
			: MTLIndexTypeUInt16;
		const size_t idxSize = (draw.indexFormat == RHI::GfxIndexFormat::UInt32) ? 4u : 2u;
		const NSUInteger idxOffset = static_cast<NSUInteger>(draw.indexStart) * idxSize;
		[m_impl->currentEncoder drawIndexedPrimitives:prim
			indexCount:draw.indexCount
			indexType:idxType
			indexBuffer:indexBuffer
			indexBufferOffset:idxOffset
			instanceCount:1
			baseVertex:static_cast<NSInteger>(draw.baseVertex)
			baseInstance:0];
	}
	else
	{
		[m_impl->currentEncoder drawPrimitives:prim vertexStart:0 vertexCount:draw.vertexCount];
	}

	return true;
}

bool MetalBackend::present()
{
	@autoreleasepool
	{
		if (!m_impl->deviceReady)
		{
			return false;
		}

		m_impl->endActiveEncoder();
		if (m_impl->currentCommandBuffer)
		{
			if (m_impl->currentDrawable)
			{
				[m_impl->currentCommandBuffer presentDrawable:m_impl->currentDrawable];
			}
			std::shared_ptr<std::atomic<uint64_t>> completedPtr = m_impl->completedFrameId;
			const uint64_t submittedFrame = m_impl->currentFrameId;
			__block dispatch_semaphore_t sem = m_impl->inFlightSemaphore;
			[m_impl->currentCommandBuffer addCompletedHandler:^(id<MTLCommandBuffer>) {
				if (completedPtr)
				{
					uint64_t prev = completedPtr->load(std::memory_order_acquire);
					while (prev < submittedFrame &&
						!completedPtr->compare_exchange_weak(prev, submittedFrame,
							std::memory_order_release, std::memory_order_acquire))
					{
					}
				}
				if (sem)
				{
					dispatch_semaphore_signal(sem);
				}
			}];
			[m_impl->currentCommandBuffer commit];
			m_impl->lastSubmittedCommandBuffer = m_impl->currentCommandBuffer;
			m_impl->currentCommandBuffer = nil;
			m_impl->currentDrawable = nil;
			m_impl->frameStarted = false;
			m_impl->frameIndex = (m_impl->frameIndex + 1u) % kFramesInFlight;
			++m_impl->currentFrameId;
		}
		m_impl->refreshDrawableSize();
		return true;
	}
}

} // namespace Metal
} // namespace Graphics
} // namespace GeneralsX
