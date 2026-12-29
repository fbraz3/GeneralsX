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
#include "GeneralsX/Diagnostics/PerfStats.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#endif

#import <AppKit/AppKit.h>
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
inline constexpr size_t kMaxDynamicPoolEntries = 6u;

std::atomic<MetalBackend *> g_activeMetalBackend{ nullptr };

struct PipelineKey
{
	bool isFfp = false;
	uint8_t instancingMode = 0u; // 0=none, 1=rigid, 2=billboard
	uint8_t combinerVariant = 0u; // 0=combiner_fs, 1=no_discard, 2=fast_tex0_mod, 3=fast_diffuse
	uint32_t colorFormat = 0u;
	uint32_t depthFormat = 0u;
	uint8_t sampleCount = 1u;
	bool alphaBlendEnable = false;
	uint8_t srcBlend = 0u;
	uint8_t dstBlend = 0u;
	uint8_t blendOp = 0u;
	uint8_t colorWriteMask = 0x0fu;
	RHI::VertexShaderHandle vertexShader = RHI::kInvalidVertexShader;
	RHI::PixelShaderHandle pixelShader = RHI::kInvalidPixelShader;
	RHI::GfxVertexLayout layout = {};

	bool operator==(const PipelineKey &other) const
	{
		if (isFfp != other.isFfp ||
			instancingMode != other.instancingMode ||
			combinerVariant != other.combinerVariant ||
			colorFormat != other.colorFormat ||
			depthFormat != other.depthFormat ||
			sampleCount != other.sampleCount ||
			alphaBlendEnable != other.alphaBlendEnable ||
			srcBlend != other.srcBlend ||
			dstBlend != other.dstBlend ||
			blendOp != other.blendOp ||
			colorWriteMask != other.colorWriteMask ||
			vertexShader != other.vertexShader ||
			pixelShader != other.pixelShader)
		{
			return false;
		}
		if (!isFfp || vertexShader != RHI::kInvalidVertexShader)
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
		mix(key.instancingMode);
		mix(key.combinerVariant);
		mix(key.colorFormat);
		mix(key.depthFormat);
		mix(key.sampleCount);
		mix(key.alphaBlendEnable ? 1ull : 0ull);
		mix(key.srcBlend);
		mix(key.dstBlend);
		mix(key.blendOp);
		mix(key.colorWriteMask);
		mix(key.vertexShader);
		mix(key.pixelShader);
		if (key.isFfp && key.vertexShader == RHI::kInvalidVertexShader)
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

MTLBlendFactor toMTLBlendFactorRgb(RHI::GfxBlendFactor factor)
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

MTLBlendFactor toMTLBlendFactorAlpha(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::Zero:        return MTLBlendFactorZero;
		case RHI::GfxBlendFactor::One:         return MTLBlendFactorOne;
		case RHI::GfxBlendFactor::SrcColor:
		case RHI::GfxBlendFactor::SrcAlpha:    return MTLBlendFactorSourceAlpha;
		case RHI::GfxBlendFactor::InvSrcColor:
		case RHI::GfxBlendFactor::InvSrcAlpha: return MTLBlendFactorOneMinusSourceAlpha;
		case RHI::GfxBlendFactor::DstColor:
		case RHI::GfxBlendFactor::DstAlpha:    return MTLBlendFactorDestinationAlpha;
		case RHI::GfxBlendFactor::InvDstColor:
		case RHI::GfxBlendFactor::InvDstAlpha: return MTLBlendFactorOneMinusDestinationAlpha;
		default:                               return MTLBlendFactorOne;
	}
}

MTLBlendOperation toMTLBlendOp(RHI::GfxBlendOp op)
{
	switch (op)
	{
		case RHI::GfxBlendOp::Subtract:    return MTLBlendOperationSubtract;
		case RHI::GfxBlendOp::RevSubtract: return MTLBlendOperationReverseSubtract;
		case RHI::GfxBlendOp::Min:         return MTLBlendOperationMin;
		case RHI::GfxBlendOp::Max:         return MTLBlendOperationMax;
		case RHI::GfxBlendOp::Add:
		default:                           return MTLBlendOperationAdd;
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
		case RHI::GfxAddressMode::Clamp:
		case RHI::GfxAddressMode::Border: return MTLSamplerAddressModeClampToEdge;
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
		const RHI::GfxVertexAttribute &attr = layout.attributes[i];
		switch (attr.semantic)
		{
			case RHI::GfxVertexAttrSemantic::Normal:   flags |= kMetalFvfFlag_HasNormal; break;
			case RHI::GfxVertexAttrSemantic::Diffuse:  flags |= kMetalFvfFlag_HasDiffuse; break;
			case RHI::GfxVertexAttrSemantic::Specular: flags |= kMetalFvfFlag_HasSpecular; break;
			case RHI::GfxVertexAttrSemantic::TexCoord0:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kMetalFvfFlag_Tex0Is2D;
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord1:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kMetalFvfFlag_Tex1Is2D;
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord2:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kMetalFvfFlag_Tex2Is2D;
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord3:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kMetalFvfFlag_Tex3Is2D;
				break;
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
		std::vector<id<MTLDevice>> mappedDevices;
		candidates.reserve([devices count]);
		mappedDevices.reserve([devices count]);
		for (id<MTLDevice> dev in devices)
		{
			if (dev.isHeadless)
			{
				continue;
			}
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
			mappedDevices.push_back(dev);
		}
		if (!candidates.empty())
		{
			const int best = chooseBestGpu(candidates.data(), candidates.size());
			if (best >= 0 && static_cast<size_t>(best) < mappedDevices.size())
			{
				return mappedDevices[static_cast<size_t>(best)];
			}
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

uint64_t makeDepthKey(uint32_t width, uint32_t height, uint32_t sampleCount)
{
	return (static_cast<uint64_t>(width) << 36) |
		(static_cast<uint64_t>(height) << 8) |
		static_cast<uint64_t>(sampleCount & 0xffu);
}

struct PooledTexture
{
	id<MTLTexture> texture = nil;
	uint64_t lastUsedFrame = 0u;
};

struct MTLTextureResource
{
	bool alive = false;
	id<MTLTexture> texture = nil;
	RHI::GfxTextureDesc desc;
	MTLPixelFormat mtlFormat = MTLPixelFormatInvalid;
	bool isShared = false;
	std::vector<PooledTexture> pool;
	size_t activePoolIndex = 0u;
};

struct PooledBuffer
{
	id<MTLBuffer> buffer = nil;
	uint64_t lastUsedFrame = 0u;
};

struct MTLBufferResource
{
	bool alive = false;
	id<MTLBuffer> buffer = nil;
	RHI::GfxBufferDesc desc;
	std::vector<PooledBuffer> pool;
	size_t activePoolIndex = 0u;
	bool isPrivate = false;
	bool mapped = false;
};

struct MTLCustomPixelShader
{
	id<MTLLibrary> library = nil;
	id<MTLFunction> function = nil;
};

struct MTLCustomVertexShader
{
	id<MTLLibrary> library = nil;
	id<MTLFunction> function = nil;
	std::vector<MetalVsInputElement> inputs;
};

struct FrameRingResources
{
	id<MTLBuffer> uniformBuffer = nil;
	size_t uniformOffset = 0u;
	std::vector<id<MTLBuffer>> overflowUniformBuffers;
	id<MTLBuffer> canonicalBuffer = nil;
	size_t canonicalCapacity = 0u;
	size_t canonicalOffset = 0u;
	std::vector<id<MTLBuffer>> overflowCanonicalBuffers;
	std::vector<id<MTLBuffer>> transientBuffers;
};

} // namespace

struct MetalBackend::Impl
{
	std::string *externalErrorSink = nullptr;
	SDL_Window *window = nullptr;
#ifdef SAGE_USE_SDL3
	SDL_MetalView metalView = nullptr;
#endif
	NSView *embeddedMetalView = nil;
	CAMetalLayer *metalLayer = nil;
	id<MTLDevice> device = nil;
	id<MTLCommandQueue> commandQueue = nil;
	id<MTLLibrary> shaderLibrary = nil;
	id<MTLFunction> canonicalVS = nil;
	id<MTLFunction> ffpVS = nil;
	id<MTLFunction> ffpInstancedVS = nil;
	id<MTLFunction> ffpBillboardVS = nil;
	id<MTLFunction> combinerFS = nil;
	id<MTLFunction> combinerNoDiscardFS = nil;
	id<MTLFunction> combinerFastTex0ModFS = nil;
	id<MTLFunction> combinerFastDiffuseFS = nil;

	id<MTLTexture> whiteTexture = nil;
	id<MTLTexture> gammaTexture = nil;
	bool gammaEnabled = false;

	id<MTLTexture> mainDepthTexture = nil;
	uint32_t mainDepthW = 0u;
	uint32_t mainDepthH = 0u;
	id<MTLTexture> msaaColorTexture = nil;
	id<MTLTexture> msaaDepthTexture = nil;
	uint32_t msaaW = 0u;
	uint32_t msaaH = 0u;
	uint32_t msaaSamples = 0u;
	std::unordered_map<uint64_t, id<MTLTexture>> offscreenDepthCache;

	id<MTLBuffer> defaultAttrBuffer = nil;

	dispatch_semaphore_t inFlightSemaphore = nil;
	std::array<FrameRingResources, kFramesInFlight> frameRings = {};
	uint32_t frameIndex = 0u;
	uint64_t currentFrameId = 1u;
	std::shared_ptr<std::atomic<uint64_t>> completedFrameId = std::make_shared<std::atomic<uint64_t>>(0u);
	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Asynchronous GPU frame duration for Dynamic Resolution Scaling
	std::shared_ptr<std::atomic<uint64_t>> lastGpuFrameTimeNs = std::make_shared<std::atomic<uint64_t>>(0u);
	std::shared_ptr<std::atomic<uint64_t>> lastGpuFrameSeq = std::make_shared<std::atomic<uint64_t>>(0u);

	id<MTLCommandBuffer> currentCommandBuffer = nil;
	id<MTLCommandBuffer> lastSubmittedCommandBuffer = nil;
	id<CAMetalDrawable> currentDrawable = nil;
	id<MTLRenderCommandEncoder> currentEncoder = nil;
	bool frameStarted = false;
	bool onscreenClearedThisFrame = false;
	bool onscreenDepthClearedThisFrame = false;
	bool pendingReopenTarget = false;
	RHI::GfxRenderTargetBinding savedTarget = {};
	RHI::GfxViewport savedViewport = {};

	bool hasActiveTarget = false;
	RHI::GfxRenderTargetBinding activeTarget = {};
	MTLPixelFormat activeColorFormat = MTLPixelFormatBGRA8Unorm;
	MTLPixelFormat activeDepthFormat = MTLPixelFormatDepth32Float_Stencil8;
	uint8_t activeSampleCount = 1u;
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
	MTLTriangleFillMode boundFillMode = MTLTriangleFillModeFill;
	bool fillModeInitialized = false;
	int32_t boundZBias = 0;
	bool zBiasInitialized = false;
	uint32_t boundStencilRef = 0u;
	bool stencilRefInitialized = false;
	std::array<id<MTLTexture>, 5> boundTextures = {};
	std::array<id<MTLSamplerState>, 4> boundSamplers = {};
	std::array<uint64_t, 4> lastSamplerKeys = {};
	std::array<bool, 4> hasLastSamplerKey = {};
	id<MTLBuffer> boundVertexBuffer = nil;
	uint32_t boundVertexOffset = 0u;
	bool defaultAttrBound = false;
	bool hasLastCombinerBlock = false;
	uint32_t lastCombinerVersion = 0u;
	bool lastCombinerGamma = false;
	MetalCombinerUniformBlock lastCombinerBlock = {};
	bool hasLastPsConstantsBlock = false;
	MetalPsConstantsBlock lastPsConstantsBlock = {};
	bool hasLastVsCustomBlock = false;
	MetalVsCustomConstantsBlock lastVsCustomBlock = {};
	bool hasLastVertexBlock = false;
	uint64_t lastVertexUniformVersion = 0u;
	uint32_t lastVertexFvfFlags = 0u;
	float lastVertexPixW = 0.0f;
	float lastVertexPixH = 0.0f;

	RHI::GfxSwapchainDesc swapchain = {};
	RHI::GfxAdapterInfo cachedAdapterInfo = {};
	std::string lastError;
	bool deviceReady = false;

	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Flat O(1) handle tables for textures & buffers instead of unordered_map.
	std::vector<MTLTextureResource> textureSlots = std::vector<MTLTextureResource>(1u);
	std::vector<RHI::TextureHandle> freeTextureHandles;
	std::vector<MTLBufferResource> bufferSlots = std::vector<MTLBufferResource>(1u);
	std::vector<RHI::BufferHandle> freeBufferHandles;
	std::unordered_map<RHI::PixelShaderHandle, MTLCustomPixelShader> pixelShaders;
	std::unordered_map<RHI::VertexShaderHandle, MTLCustomVertexShader> vertexShaders;
	std::unordered_map<uint64_t, id<MTLSamplerState>> samplerCache;
	std::unordered_map<PipelineKey, id<MTLRenderPipelineState>, PipelineKeyHash> pipelineCache;
	std::unordered_map<DepthStencilKey, id<MTLDepthStencilState>, DepthStencilKeyHash> depthStencilCache;
	RHI::PixelShaderHandle nextPixelShaderHandle = 1u;
	RHI::VertexShaderHandle nextVertexShaderHandle = 1u;

	MTLTextureResource *findTexture(RHI::TextureHandle handle)
	{
		if (handle == RHI::kInvalidTexture || handle >= textureSlots.size() || !textureSlots[handle].alive)
		{
			return nullptr;
		}
		return &textureSlots[handle];
	}

	MTLBufferResource *findBuffer(RHI::BufferHandle handle)
	{
		if (handle == RHI::kInvalidBuffer || handle >= bufferSlots.size() || !bufferSlots[handle].alive)
		{
			return nullptr;
		}
		return &bufferSlots[handle];
	}

	void setError(const std::string &err)
	{
		lastError = err;
		if (externalErrorSink)
		{
			*externalErrorSink = err;
		}
	}

	void resetEncoderCaches()
	{
		boundPipeline = nil;
		hasLastPipelineKey = false;
		boundDepthStencil = nil;
		hasLastDepthStencilKey = false;
		cullInitialized = false;
		fillModeInitialized = false;
		zBiasInitialized = false;
		stencilRefInitialized = false;
		boundTextures.fill(nil);
		boundSamplers.fill(nil);
		hasLastSamplerKey.fill(false);
		boundVertexBuffer = nil;
		boundVertexOffset = 0u;
		defaultAttrBound = false;
		hasLastCombinerBlock = false;
		lastCombinerVersion = 0u;
		lastCombinerGamma = false;
		hasLastPsConstantsBlock = false;
		hasLastVsCustomBlock = false;
		hasLastVertexBlock = false;
		lastVertexUniformVersion = 0u;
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

	void pauseEncoderForBlitIfNeeded()
	{
		if (currentEncoder && hasActiveTarget)
		{
			GeneralsX::Diagnostics::PerfStats::incPassBreak();
			savedTarget = activeTarget;
			savedViewport = currentViewport;
			pendingReopenTarget = true;
			endActiveEncoder();
		}
	}

	void refreshDrawableSize()
	{
#ifdef SAGE_USE_SDL3
		if (embeddedMetalView || window)
		{
			int pixW = 0;
			int pixH = 0;
			float scale = 0.0f;
			if (embeddedMetalView)
			{
				if (embeddedMetalView.superview)
				{
					embeddedMetalView.frame = embeddedMetalView.superview.bounds;
				}
				const NSRect backingBounds = [embeddedMetalView convertRectToBacking:embeddedMetalView.bounds];
				pixW = static_cast<int>(backingBounds.size.width + 0.5);
				pixH = static_cast<int>(backingBounds.size.height + 0.5);
				if (pixW <= 0 || pixH <= 0)
				{
					pixW = static_cast<int>(swapchain.width);
					pixH = static_cast<int>(swapchain.height);
				}
				scale = embeddedMetalView.window ? static_cast<float>(embeddedMetalView.window.backingScaleFactor) : 1.0f;
			}
			else
			{
				SDL_GetWindowSizeInPixels(window, &pixW, &pixH);
				scale = SDL_GetWindowDisplayScale(window);
			}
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
						if (scale > 0.0f)
						{
							metalLayer.contentsScale = static_cast<CGFloat>(scale);
						}
					}
				}
			}
		}
#endif
	}

	id<MTLTexture> createDepthTexture(uint32_t width, uint32_t height, uint32_t sampleCount = 1u)
	{
		MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth32Float_Stencil8
			width:(std::max)(1u, width)
			height:(std::max)(1u, height)
			mipmapped:NO];
		if (sampleCount > 1u)
		{
			desc.textureType = MTLTextureType2DMultisample;
			desc.sampleCount = sampleCount;
		}
		desc.storageMode = MTLStorageModePrivate;
		desc.usage = MTLTextureUsageRenderTarget;
		return [device newTextureWithDescriptor:desc];
	}

	id<MTLTexture> ensureMainDepthTexture(uint32_t width, uint32_t height)
	{
		if (!mainDepthTexture || mainDepthW != width || mainDepthH != height)
		{
			mainDepthTexture = createDepthTexture(width, height, 1u);
			mainDepthW = width;
			mainDepthH = height;
		}
		return mainDepthTexture;
	}

	bool ensureMsaaTargets(uint32_t width, uint32_t height, uint32_t samples)
	{
		if (!width || !height || samples <= 1u)
		{
			return false;
		}
		if (msaaColorTexture && msaaDepthTexture && msaaW == width && msaaH == height && msaaSamples == samples)
		{
			return true;
		}
		MTLTextureDescriptor *colorDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:metalLayer.pixelFormat
			width:width
			height:height
			mipmapped:NO];
		colorDesc.textureType = MTLTextureType2DMultisample;
		colorDesc.sampleCount = samples;
		colorDesc.storageMode = MTLStorageModePrivate;
		colorDesc.usage = MTLTextureUsageRenderTarget;
		msaaColorTexture = [device newTextureWithDescriptor:colorDesc];
		msaaDepthTexture = createDepthTexture(width, height, samples);
		if (msaaColorTexture && msaaDepthTexture)
		{
			msaaW = width;
			msaaH = height;
			msaaSamples = samples;
			return true;
		}
		msaaColorTexture = nil;
		msaaDepthTexture = nil;
		return false;
	}

	id<MTLTexture> ensureOffscreenDepthTexture(uint32_t width, uint32_t height, uint32_t sampleCount = 1u)
	{
		const uint64_t key = makeDepthKey(width, height, sampleCount);
		const auto it = offscreenDepthCache.find(key);
		if (it != offscreenDepthCache.end())
		{
			return it->second;
		}
		id<MTLTexture> depthTex = createDepthTexture(width, height, sampleCount);
		if (depthTex)
		{
			offscreenDepthCache.emplace(key, depthTex);
		}
		return depthTex;
	}

	bool uploadBytesToPrivateTexture(
		id<MTLTexture> dstTex,
		uint32_t mipLevel,
		uint32_t width,
		uint32_t height,
		const uint8_t *data,
		uint32_t rowPitch,
		uint32_t rowCount)
	{
		if (!dstTex || !data || !width || !height || !rowCount || !rowPitch)
		{
			return false;
		}
		const size_t totalBytes = static_cast<size_t>(rowPitch) * rowCount;
		id<MTLBuffer> staging = [device newBufferWithBytes:data length:totalBytes options:MTLResourceStorageModeShared];
		if (!staging)
		{
			return false;
		}

		pauseEncoderForBlitIfNeeded();

		id<MTLCommandBuffer> cmdBuf = currentCommandBuffer;
		bool temporaryCmdBuf = false;
		if (!cmdBuf)
		{
			cmdBuf = [commandQueue commandBuffer];
			temporaryCmdBuf = true;
		}
		if (!cmdBuf)
		{
			return false;
		}

		id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
		if (!blit)
		{
			return false;
		}
		[blit copyFromBuffer:staging
			sourceOffset:0
			sourceBytesPerRow:rowPitch
			sourceBytesPerImage:totalBytes
			sourceSize:MTLSizeMake(width, height, 1)
			toTexture:dstTex
			destinationSlice:0
			destinationLevel:mipLevel
			destinationOrigin:MTLOriginMake(0, 0, 0)];
		[blit endEncoding];

		if (temporaryCmdBuf)
		{
			[cmdBuf addCompletedHandler:^(id<MTLCommandBuffer>) {
				(void)staging;
			}];
			[cmdBuf commit];
		}
		else
		{
			frameRings[frameIndex].transientBuffers.push_back(staging);
		}
		return true;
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
			(static_cast<uint64_t>(state.maxMipLevel & 255u) << 14) |
			(static_cast<uint64_t>(state.maxAnisotropy & 31u) << 22);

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

			// Keep MTLSamplerMipFilterNearest when mipDisable is true so lodMinClamp/lodMaxClamp works cleanly
			if (state.mipDisable)
			{
				desc.mipFilter = MTLSamplerMipFilterNearest;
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
			desc.depthWriteEnabled = (key.depthTestEnable && key.depthWriteEnable) ? YES : NO;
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
			if (key.vertexShader != RHI::kInvalidVertexShader)
			{
				const auto vsIt = vertexShaders.find(key.vertexShader);
				desc.vertexFunction = (vsIt != vertexShaders.end() && vsIt->second.function) ? vsIt->second.function : ffpVS;
			}
			else if (key.isFfp && key.instancingMode == 2u)
			{
				desc.vertexFunction = ffpBillboardVS;
			}
			else
			{
				desc.vertexFunction = key.isFfp ? (key.instancingMode == 1u ? ffpInstancedVS : ffpVS) : canonicalVS;
			}

			if (key.pixelShader != RHI::kInvalidPixelShader)
			{
				const auto psIt = pixelShaders.find(key.pixelShader);
				desc.fragmentFunction = (psIt != pixelShaders.end() && psIt->second.function) ? psIt->second.function : combinerFS;
			}
			else if (key.combinerVariant == 3u && combinerFastDiffuseFS)
			{
				desc.fragmentFunction = combinerFastDiffuseFS;
			}
			else if (key.combinerVariant == 2u && combinerFastTex0ModFS)
			{
				desc.fragmentFunction = combinerFastTex0ModFS;
			}
			else if (key.combinerVariant == 1u && combinerNoDiscardFS)
			{
				desc.fragmentFunction = combinerNoDiscardFS;
			}
			else
			{
				desc.fragmentFunction = combinerFS;
			}

			if (key.isFfp && key.instancingMode == 2u)
			{
				desc.vertexDescriptor = nil;
			}
			else
			{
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
			else if (key.vertexShader != RHI::kInvalidVertexShader)
			{
				const auto vsIt = vertexShaders.find(key.vertexShader);
				if (vsIt != vertexShaders.end())
				{
					for (const MetalVsInputElement &el : vsIt->second.inputs)
					{
						MTLVertexFormat vfmt = MTLVertexFormatFloat4;
						switch (el.dataType)
						{
							case 0u: vfmt = MTLVertexFormatFloat; break;
							case 1u: vfmt = MTLVertexFormatFloat2; break;
							case 2u: vfmt = MTLVertexFormatFloat3; break;
							case 3u: vfmt = MTLVertexFormatFloat4; break;
							case 4u: vfmt = MTLVertexFormatUChar4Normalized; break;
							case 5u: vfmt = MTLVertexFormatUChar4; break;
							case 6u: vfmt = MTLVertexFormatShort2; break;
							case 7u: vfmt = MTLVertexFormatShort4; break;
							default: break;
						}
						vdesc.attributes[el.semanticIndex].format = vfmt;
						vdesc.attributes[el.semanticIndex].offset = el.offset;
						vdesc.attributes[el.semanticIndex].bufferIndex = 0;
					}
				}
				vdesc.layouts[0].stride = key.layout.stride > 0u ? key.layout.stride : 16u;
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
			}
			desc.rasterSampleCount = key.sampleCount > 0u ? key.sampleCount : 1u;

			MTLRenderPipelineColorAttachmentDescriptor *color0 = desc.colorAttachments[0];
			color0.pixelFormat = static_cast<MTLPixelFormat>(key.colorFormat);
			color0.blendingEnabled = key.alphaBlendEnable ? YES : NO;
			if (key.alphaBlendEnable)
			{
				const MTLBlendOperation mtlOp = toMTLBlendOp(static_cast<RHI::GfxBlendOp>(key.blendOp));
				color0.rgbBlendOperation = mtlOp;
				color0.alphaBlendOperation = mtlOp;
				color0.sourceRGBBlendFactor = toMTLBlendFactorRgb(static_cast<RHI::GfxBlendFactor>(key.srcBlend));
				color0.sourceAlphaBlendFactor = toMTLBlendFactorAlpha(static_cast<RHI::GfxBlendFactor>(key.srcBlend));
				color0.destinationRGBBlendFactor = toMTLBlendFactorRgb(static_cast<RHI::GfxBlendFactor>(key.dstBlend));
				color0.destinationAlphaBlendFactor = toMTLBlendFactorAlpha(static_cast<RHI::GfxBlendFactor>(key.dstBlend));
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
				setError(error
					? std::string("Failed to create Metal render pipeline: ") + [[error localizedDescription] UTF8String]
					: "Failed to create Metal render pipeline");
				fprintf(stderr, "ERROR: MetalBackend - %s\n", lastError.c_str());
				return nil;
			}
			pipelineCache.emplace(key, pso);
			return pso;
		}
	}

	uint8_t selectCombinerVariant(const RHI::GfxDrawBindings &bindings, bool forceGammaDisable = false) const
	{
		return RHI::selectCombinerVariant(bindings, gammaEnabled && !forceGammaDisable, true);
	}

	PipelineKey makePipelineKey(
		bool isFfp,
		const RHI::GfxPipelineState &pipeline,
		RHI::VertexShaderHandle vsHandle,
		RHI::PixelShaderHandle psHandle,
		const RHI::GfxVertexLayout *vertexLayout,
		uint8_t instancingMode = 0u,
		uint8_t combinerVariant = 0u) const
	{
		PipelineKey key;
		key.isFfp = isFfp;
		key.instancingMode = instancingMode;
		key.combinerVariant = combinerVariant;
		key.colorFormat = static_cast<uint32_t>(activeColorFormat);
		key.depthFormat = static_cast<uint32_t>(activeDepthFormat);
		key.sampleCount = activeSampleCount;
		key.alphaBlendEnable = pipeline.alphaBlendEnable;
		if (pipeline.alphaBlendEnable)
		{
			key.srcBlend = static_cast<uint8_t>(pipeline.srcBlend);
			key.dstBlend = static_cast<uint8_t>(pipeline.dstBlend);
			key.blendOp = static_cast<uint8_t>(pipeline.blendOp);
		}
		key.colorWriteMask = static_cast<uint8_t>(pipeline.colorWriteMask & 0x0fu);
		key.vertexShader = vsHandle;
		key.pixelShader = psHandle;
		if (isFfp && vertexLayout)
		{
			key.layout.stride = vertexLayout->stride;
			if (vsHandle == RHI::kInvalidVertexShader)
			{
				key.layout = *vertexLayout;
			}
		}
		return key;
	}

	// GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Return false when PSO creation fails so callers never draw with a stale pipeline.
	bool bindPipelineForDraw(
		bool isFfp,
		const RHI::GfxPipelineState &pipeline,
		RHI::VertexShaderHandle vsHandle,
		RHI::PixelShaderHandle psHandle,
		const RHI::GfxVertexLayout *vertexLayout,
		uint8_t instancingMode = 0u,
		uint8_t combinerVariant = 0u)
	{
		const PipelineKey key = makePipelineKey(isFfp, pipeline, vsHandle, psHandle, vertexLayout, instancingMode, combinerVariant);
		if (hasLastPipelineKey && boundPipeline && key == lastPipelineKey)
		{
			return true;
		}
		id<MTLRenderPipelineState> pso = getOrCreatePipeline(key);
		if (!pso)
		{
			return false;
		}
		if (pso != boundPipeline)
		{
			[currentEncoder setRenderPipelineState:pso];
			boundPipeline = pso;
		}
		lastPipelineKey = key;
		hasLastPipelineKey = true;
		return true;
	}

	// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Shared dynamic buffer pool trimming for updateBuffer and mapBuffer.
	void trimDynamicBufferPool(MTLBufferResource &res, uint64_t done, size_t &chosenIdx)
	{
		if (res.pool.size() <= kMaxDynamicPoolEntries)
		{
			return;
		}
		for (size_t i = res.pool.size(); i > 0u;)
		{
			--i;
			if (i != res.activePoolIndex && i != chosenIdx &&
				res.pool[i].lastUsedFrame + 8u < currentFrameId &&
				res.pool[i].lastUsedFrame <= done)
			{
				if (chosenIdx != res.pool.size() && chosenIdx > i)
				{
					--chosenIdx;
				}
				if (res.activePoolIndex > i)
				{
					--res.activePoolIndex;
				}
				res.pool.erase(res.pool.begin() + static_cast<ptrdiff_t>(i));
			}
		}
	}

	bool ensureUniformCapacity(FrameRingResources &ring, size_t bytes, __strong id<MTLBuffer> &outBuffer, size_t &outOffset)
	{
		const size_t aligned = ((bytes + kUniformAlignment - 1u) / kUniformAlignment) * kUniformAlignment;
		if (ring.uniformOffset + aligned > [ring.uniformBuffer length])
		{
			const size_t nextCap = (std::max)(kUniformRingBytes, aligned);
			id<MTLBuffer> nextBuf = [device newBufferWithLength:nextCap options:MTLResourceStorageModeShared];
			if (!nextBuf)
			{
				setError("Metal uniform overflow allocation failed");
				return false;
			}
			ring.overflowUniformBuffers.push_back(ring.uniformBuffer);
			ring.uniformBuffer = nextBuf;
			ring.uniformOffset = 0u;
		}
		outBuffer = ring.uniformBuffer;
		outOffset = ring.uniformOffset;
		ring.uniformOffset += aligned;
		return true;
	}

	bool ensureCanonicalCapacity(FrameRingResources &ring, size_t bytes, size_t align, size_t &outOffset)
	{
		const size_t start = ((ring.canonicalOffset + align - 1u) / align) * align;
		if (start + bytes > ring.canonicalCapacity)
		{
			const size_t newCap = (std::max)(ring.canonicalCapacity * 2u, bytes);
			id<MTLBuffer> bigger = [device newBufferWithLength:newCap options:MTLResourceStorageModeShared];
			if (!bigger)
			{
				return false;
			}
			if (ring.canonicalBuffer)
			{
				ring.overflowCanonicalBuffers.push_back(ring.canonicalBuffer);
			}
			ring.canonicalBuffer = bigger;
			ring.canonicalCapacity = newCap;
			outOffset = 0u;
			ring.canonicalOffset = bytes;
			return true;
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
		const RHI::GfxDrawBindings &bindings,
		bool forceGammaDisable = false)
	{
		DepthStencilKey dsKey;
		dsKey.depthTestEnable = pipeline.depthTestEnable;
		dsKey.depthWriteEnable = pipeline.depthTestEnable && pipeline.depthWriteEnable;
		dsKey.depthFunc = static_cast<uint8_t>(pipeline.depthTestEnable ? pipeline.depthFunc : RHI::GfxCompareFunc::Always);
		dsKey.stencilEnable = pipeline.stencilEnable;
		if (pipeline.stencilEnable)
		{
			dsKey.stencilFunc = static_cast<uint8_t>(pipeline.stencilFunc);
			dsKey.stencilFail = static_cast<uint8_t>(pipeline.stencilFail);
			dsKey.stencilDepthFail = static_cast<uint8_t>(pipeline.stencilDepthFail);
			dsKey.stencilPass = static_cast<uint8_t>(pipeline.stencilPass);
			dsKey.stencilReadMask = static_cast<uint8_t>(pipeline.stencilReadMask & 0xffu);
			dsKey.stencilWriteMask = static_cast<uint8_t>(pipeline.stencilWriteMask & 0xffu);
		}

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

		const MTLTriangleFillMode mtlFill = (pipeline.fillMode == RHI::GfxFillMode::Wireframe)
			? MTLTriangleFillModeLines
			: MTLTriangleFillModeFill;
		if (!fillModeInitialized || mtlFill != boundFillMode)
		{
			[currentEncoder setTriangleFillMode:mtlFill];
			boundFillMode = mtlFill;
			fillModeInitialized = true;
		}

		if (!zBiasInitialized || pipeline.zBias != boundZBias)
		{
			[currentEncoder setDepthBias:static_cast<float>(pipeline.zBias) * -2.0f slopeScale:0.0f clamp:0.0f];
			boundZBias = pipeline.zBias;
			zBiasInitialized = true;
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
			const bool hasTexture = (bindings.textures[stage] != RHI::kInvalidTexture);
			if (hasTexture)
			{
				MTLTextureResource *texRes = findTexture(bindings.textures[stage]);
				if (texRes && texRes->texture)
				{
					tex = texRes->texture;
					if (texRes->isShared && texRes->activePoolIndex < texRes->pool.size())
					{
						texRes->pool[texRes->activePoolIndex].lastUsedFrame = currentFrameId;
					}
				}
			}
			if (tex != boundTextures[stage])
			{
				[currentEncoder setFragmentTexture:tex atIndex:stage];
				boundTextures[stage] = tex;
			}

			if (!hasTexture && boundSamplers[stage] != nil)
			{
				continue;
			}

			const RHI::GfxSamplerState &sState = bindings.samplers[stage];
			const uint64_t sKey = static_cast<uint64_t>(sState.addressU) |
				(static_cast<uint64_t>(sState.addressV) << 3) |
				(static_cast<uint64_t>(sState.magFilter) << 6) |
				(static_cast<uint64_t>(sState.minFilter) << 8) |
				(static_cast<uint64_t>(sState.mipFilter) << 10) |
				(static_cast<uint64_t>(sState.mipDisable) << 12) |
				(static_cast<uint64_t>(sState.anisotropic) << 13) |
				(static_cast<uint64_t>(sState.maxMipLevel & 255u) << 14) |
				(static_cast<uint64_t>(sState.maxAnisotropy & 31u) << 22);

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

		const bool useGamma = gammaEnabled && !forceGammaDisable;
		id<MTLTexture> lutTex = useGamma ? gammaTexture : whiteTexture;
		if (lutTex != boundTextures[4])
		{
			[currentEncoder setFragmentTexture:lutTex atIndex:4];
			boundTextures[4] = lutTex;
		}

		// GeneralsX @performance Mr. Meeseeks 24/12/2026 Skip combiner packing & memcmp when combinerVersion and gamma match.
		const bool combinerVersionHit = (hasLastCombinerBlock &&
			bindings.combinerVersion != 0u &&
			bindings.combinerVersion == lastCombinerVersion &&
			useGamma == lastCombinerGamma);
		if (!combinerVersionHit)
		{
			const MetalCombinerUniformBlock combinerBlock = packMetalCombinerUniformBlock(bindings, useGamma);
			if (!hasLastCombinerBlock ||
				std::memcmp(&combinerBlock, &lastCombinerBlock, sizeof(combinerBlock)) != 0)
			{
				FrameRingResources &ring = frameRings[frameIndex];
				id<MTLBuffer> targetBuf = nil;
				size_t offset = 0u;
				if (ensureUniformCapacity(ring, sizeof(MetalCombinerUniformBlock), targetBuf, offset))
				{
					std::memcpy(static_cast<uint8_t *>([targetBuf contents]) + offset,
						&combinerBlock, sizeof(MetalCombinerUniformBlock));
					[currentEncoder setFragmentBuffer:targetBuf offset:offset atIndex:0];
					lastCombinerBlock = combinerBlock;
					hasLastCombinerBlock = true;
				}
			}
			lastCombinerVersion = bindings.combinerVersion;
			lastCombinerGamma = useGamma;
		}

		if (bindings.pixelShader != RHI::kInvalidPixelShader)
		{
			MetalPsConstantsBlock psConsts;
			for (size_t i = 0u; i < 8u; ++i)
			{
				for (size_t c = 0u; c < 4u; ++c)
				{
					psConsts.constants[i][c] = bindings.pixelShaderConstants[i][c];
				}
			}
			// GeneralsX @performance Mr. Meeseeks 24/12/2026 Skip PS constant ring upload and bind when unchanged.
			if (!hasLastPsConstantsBlock ||
				std::memcmp(&psConsts, &lastPsConstantsBlock, sizeof(psConsts)) != 0)
			{
				FrameRingResources &ring = frameRings[frameIndex];
				id<MTLBuffer> targetBuf = nil;
				size_t offset = 0u;
				if (ensureUniformCapacity(ring, sizeof(MetalPsConstantsBlock), targetBuf, offset))
				{
					std::memcpy(static_cast<uint8_t *>([targetBuf contents]) + offset,
						&psConsts, sizeof(MetalPsConstantsBlock));
					[currentEncoder setFragmentBuffer:targetBuf offset:offset atIndex:1];
					lastPsConstantsBlock = psConsts;
					hasLastPsConstantsBlock = true;
				}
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

MetalBackend::MetalBackend(std::string *externalErrorSink) :
	m_impl(std::make_unique<Impl>())
{
	m_impl->externalErrorSink = externalErrorSink;
	g_activeMetalBackend.store(this, std::memory_order_release);
}

MetalBackend::~MetalBackend()
{
	destroyDevice();
	MetalBackend *expected = this;
	g_activeMetalBackend.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

const std::string &MetalBackend::lastError() const
{
	return m_impl->lastError;
}

bool MetalBackend::canSubmitFrameActive()
{
	MetalBackend *active = g_activeMetalBackend.load(std::memory_order_acquire);
	return active ? active->canSubmitFrame() : true;
}

bool MetalBackend::canSubmitFrame() const
{
	// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Drain ARC autoreleased ObjC objects in canSubmitFrame (issue #543).
	@autoreleasepool
	{
#ifdef SAGE_USE_SDL3
		if (!m_impl->deviceReady || (!m_impl->window && !m_impl->embeddedMetalView))
		{
			return false;
		}
		if (m_impl->window)
		{
			const SDL_WindowFlags flags = SDL_GetWindowFlags(m_impl->window);
			if ((flags & SDL_WINDOW_MINIMIZED) != 0)
			{
				return false;
			}
		}
		else if (m_impl->embeddedMetalView.window && m_impl->embeddedMetalView.window.isMiniaturized)
		{
			return false;
		}
		int pixW = 0;
		int pixH = 0;
		if (m_impl->embeddedMetalView)
		{
			const NSRect backingBounds = [m_impl->embeddedMetalView convertRectToBacking:m_impl->embeddedMetalView.bounds];
			pixW = static_cast<int>(backingBounds.size.width + 0.5);
			pixH = static_cast<int>(backingBounds.size.height + 0.5);
			if (pixW <= 0 || pixH <= 0)
			{
				pixW = static_cast<int>(m_impl->swapchain.width);
				pixH = static_cast<int>(m_impl->swapchain.height);
			}
		}
		else if (m_impl->window)
		{
			SDL_GetWindowSizeInPixels(m_impl->window, &pixW, &pixH);
		}
		if (pixW <= 0 || pixH <= 0)
		{
			return false;
		}
#endif
		return true;
	}
}

bool MetalBackend::initializeAdapter()
{
	@autoreleasepool
	{
		m_impl->device = selectBestMetalDevice();
		if (!m_impl->device)
		{
			m_impl->setError("Failed to acquire a Metal device");
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			return false;
		}

		RHI::GfxAdapterInfo &info = m_impl->cachedAdapterInfo;
		info = {};
		info.driverName = "Metal";
		info.description = m_impl->device.name ? [m_impl->device.name UTF8String] : "Apple Metal GPU";
		info.whqlLevel = 1u;
		info.maxTextureSize = 8192u;
		if (@available(macOS 10.15, *))
		{
			if ([m_impl->device supportsFamily:MTLGPUFamilyApple3] ||
				[m_impl->device supportsFamily:MTLGPUFamilyMac2])
			{
				info.maxTextureSize = 16384u;
			}
		}
		info.maxAnisotropy = 16u;
		const uint64_t workingSet = static_cast<uint64_t>(m_impl->device.recommendedMaxWorkingSetSize);
		info.availableTextureMem = workingSet > 0ull
			? static_cast<uint32_t>((std::min)(workingSet, uint64_t{ 2147483647ull }))
			: (256u * 1024u * 1024u);

		info.supportsBCCompression = true;
		if (@available(macOS 11.0, *))
		{
			if ([m_impl->device respondsToSelector:@selector(supportsBCTextureCompression)])
			{
				info.supportsBCCompression = m_impl->device.supportsBCTextureCompression ? true : false;
			}
		}
		info.supportsMSAA4x = [m_impl->device supportsTextureSampleCount:4] ? true : false;
		info.supportsGpuFixedFunction = true;
		info.supportsGpuInstancing = true;
		info.supportsGpuBillboardInstancing = true;
		info.supportsZBias = true;
		info.supportsBlendOp = true;
		info.supportsBorderAddress = true;
		info.supportsGammaRamp = true;
		info.supportsDot3 = true;
		info.supportsSpecular = true;
		info.supportsBgraTextures = true;
		info.supportsBumpEnvMap = true;
		info.defaultDisplayMode = { 1024u, 768u, 60u };

#ifdef SAGE_USE_SDL3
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
		// GeneralsX @bugfix fbraz 14/12/2026 Support rendering directly into an embedded NSView* (e.g. Qt Viewport3D) without wrapping it in an SDL_Window.
		SDL_Window *sdlWin = static_cast<SDL_Window *>(GeneralsX::Graphics::getSDLWindow());
		if (!sdlWin && desc.nativeWindow)
		{
			bool isSdlWindow = false;
			if (SDL_WasInit(SDL_INIT_VIDEO))
			{
				int winCount = 0;
				SDL_Window **wins = SDL_GetWindows(&winCount);
				if (wins)
				{
					for (int i = 0; i < winCount; ++i)
					{
						if (wins[i] == desc.nativeWindow)
						{
							isSdlWindow = true;
							break;
						}
					}
					SDL_free(wins);
				}
			}
			if (isSdlWindow)
			{
				sdlWin = static_cast<SDL_Window *>(desc.nativeWindow);
			}
			else
			{
				id nativeObj = (__bridge id)desc.nativeWindow;
				if ([nativeObj isKindOfClass:[NSView class]])
				{
					NSView *cocoaView = static_cast<NSView *>(nativeObj);
					CAMetalLayer *layer = [CAMetalLayer layer];
					NSView *subview = [[NSView alloc] initWithFrame:cocoaView.bounds];
					subview.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
					subview.wantsLayer = YES;
					subview.layer = layer;
					[cocoaView addSubview:subview];
					m_impl->embeddedMetalView = subview;
					m_impl->metalLayer = layer;
					m_impl->window = nullptr;
				}
			}
		}

		if (sdlWin)
		{
			m_impl->window = sdlWin;
			m_impl->metalView = SDL_Metal_CreateView(m_impl->window);
			if (!m_impl->metalView)
			{
				m_impl->setError(std::string("SDL_Metal_CreateView failed: ") + SDL_GetError());
				fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
				return false;
			}

			m_impl->metalLayer = (__bridge CAMetalLayer *)SDL_Metal_GetLayer(m_impl->metalView);
			if (!m_impl->metalLayer)
			{
				m_impl->setError("SDL_Metal_GetLayer returned null CAMetalLayer");
				fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
				destroyDevice();
				return false;
			}
		}

		if (!m_impl->metalLayer)
		{
			m_impl->setError("No active SDL_Window or embedded NSView available for Metal layer creation");
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			return false;
		}

		m_impl->metalLayer.device = m_impl->device;
		m_impl->metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
		m_impl->metalLayer.framebufferOnly = NO;
		m_impl->metalLayer.displaySyncEnabled = (desc.presentInterval != 0u) ? YES : NO;
		m_impl->drawablePixW = m_impl->swapchain.width;
		m_impl->drawablePixH = m_impl->swapchain.height;
		m_impl->drawableSizeInitialized = false;
		m_impl->currentFrameId = 1u;
		m_impl->completedFrameId = std::make_shared<std::atomic<uint64_t>>(0u);
		m_impl->lastGpuFrameTimeNs = std::make_shared<std::atomic<uint64_t>>(0u);
		m_impl->lastGpuFrameSeq = std::make_shared<std::atomic<uint64_t>>(0u);
		m_impl->refreshDrawableSize();

		m_impl->commandQueue = [m_impl->device newCommandQueue];
		if (!m_impl->commandQueue)
		{
			m_impl->setError("Failed to create MTLCommandQueue");
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			destroyDevice();
			return false;
		}

		NSString *mslSource = [NSString stringWithUTF8String:getMetalShaderSource()];
		NSError *shaderErr = nil;
		m_impl->shaderLibrary = [m_impl->device newLibraryWithSource:mslSource options:nil error:&shaderErr];
		if (!m_impl->shaderLibrary)
		{
			m_impl->setError(shaderErr
				? std::string("Metal shader compilation failed: ") + [[shaderErr localizedDescription] UTF8String]
				: "Metal shader compilation failed");
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			destroyDevice();
			return false;
		}

		m_impl->canonicalVS = [m_impl->shaderLibrary newFunctionWithName:@"canonical_vs"];
		m_impl->ffpVS = [m_impl->shaderLibrary newFunctionWithName:@"ffp_vs"];
		m_impl->ffpInstancedVS = [m_impl->shaderLibrary newFunctionWithName:@"ffp_instanced_vs"];
		m_impl->ffpBillboardVS = [m_impl->shaderLibrary newFunctionWithName:@"ffp_billboard_vs"];
		m_impl->combinerFS = [m_impl->shaderLibrary newFunctionWithName:@"combiner_fs"];
		m_impl->combinerNoDiscardFS = [m_impl->shaderLibrary newFunctionWithName:@"combiner_no_discard_fs"];
		m_impl->combinerFastTex0ModFS = [m_impl->shaderLibrary newFunctionWithName:@"combiner_fast_tex0_mod_fs"];
		m_impl->combinerFastDiffuseFS = [m_impl->shaderLibrary newFunctionWithName:@"combiner_fast_diffuse_fs"];
		if (!m_impl->canonicalVS || !m_impl->ffpVS || !m_impl->ffpInstancedVS || !m_impl->ffpBillboardVS ||
			!m_impl->combinerFS || !m_impl->combinerNoDiscardFS || !m_impl->combinerFastTex0ModFS || !m_impl->combinerFastDiffuseFS)
		{
			m_impl->setError("Missing expected Metal shader entry points");
			fprintf(stderr, "ERROR: MetalBackend - %s\n", m_impl->lastError.c_str());
			destroyDevice();
			return false;
		}

		MTLTextureDescriptor *whiteDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
			width:1
			height:1
			mipmapped:NO];
		whiteDesc.storageMode = MTLStorageModePrivate;
		whiteDesc.usage = MTLTextureUsageShaderRead;
		m_impl->whiteTexture = [m_impl->device newTextureWithDescriptor:whiteDesc];
		const uint8_t white[4] = { 255, 255, 255, 255 };
		m_impl->uploadBytesToPrivateTexture(m_impl->whiteTexture, 0u, 1u, 1u, white, 4u, 1u);

		MTLTextureDescriptor *gammaDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
			width:256
			height:1
			mipmapped:NO];
		gammaDesc.storageMode = MTLStorageModePrivate;
		gammaDesc.usage = MTLTextureUsageShaderRead;
		m_impl->gammaTexture = [m_impl->device newTextureWithDescriptor:gammaDesc];
		std::array<uint8_t, 256u * 4u> identityLut = {};
		for (uint32_t i = 0u; i < 256u; ++i)
		{
			identityLut[i * 4u + 0u] = static_cast<uint8_t>(i);
			identityLut[i * 4u + 1u] = static_cast<uint8_t>(i);
			identityLut[i * 4u + 2u] = static_cast<uint8_t>(i);
			identityLut[i * 4u + 3u] = 255u;
		}
		m_impl->uploadBytesToPrivateTexture(m_impl->gammaTexture, 0u, 256u, 1u, identityLut.data(), 256u * 4u, 1u);
		m_impl->gammaEnabled = false;

		const float defaultAttrs[16] = {
			0.0f, 0.0f, 1.0f, 0.0f, // offset 0: normal
			1.0f, 1.0f, 1.0f, 1.0f, // offset 16: diffuse
			0.0f, 0.0f, 0.0f, 1.0f, // offset 32: specular / uvs
			0.0f, 0.0f, 0.0f, 0.0f  // offset 48: padding to 64 bytes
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
				m_impl->setError("Failed to allocate Metal per-frame ring buffers");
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
		m_impl->pendingReopenTarget = false;
		m_impl->deviceReady = true;

		fprintf(stderr, "INFO: Native Metal backend initialized (Device: %s, Drawable: %ux%u, MSAA4x: %s, BC: %s)\n",
			m_impl->cachedAdapterInfo.description.c_str(),
			m_impl->drawablePixW,
			m_impl->drawablePixH,
			m_impl->cachedAdapterInfo.supportsMSAA4x ? "yes" : "no",
			m_impl->cachedAdapterInfo.supportsBCCompression ? "yes" : "no");
		return true;
#else
		m_impl->setError("MetalBackend requires SAGE_USE_SDL3=ON");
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
		m_impl->pendingReopenTarget = false;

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

		m_impl->textureSlots.clear();
		m_impl->textureSlots.resize(1u);
		m_impl->freeTextureHandles.clear();
		m_impl->bufferSlots.clear();
		m_impl->bufferSlots.resize(1u);
		m_impl->freeBufferHandles.clear();
		m_impl->pixelShaders.clear();
		m_impl->vertexShaders.clear();
		m_impl->samplerCache.clear();
		m_impl->pipelineCache.clear();
		m_impl->depthStencilCache.clear();
		m_impl->offscreenDepthCache.clear();

		for (auto &ring : m_impl->frameRings)
		{
			ring = {};
		}
		m_impl->defaultAttrBuffer = nil;
		m_impl->msaaColorTexture = nil;
		m_impl->msaaDepthTexture = nil;
		m_impl->msaaW = 0u;
		m_impl->msaaH = 0u;
		m_impl->msaaSamples = 0u;
		m_impl->mainDepthTexture = nil;
		m_impl->mainDepthW = 0u;
		m_impl->mainDepthH = 0u;
		m_impl->whiteTexture = nil;
		m_impl->gammaTexture = nil;
		m_impl->combinerFastDiffuseFS = nil;
		m_impl->combinerFastTex0ModFS = nil;
		m_impl->combinerNoDiscardFS = nil;
		m_impl->combinerFS = nil;
		m_impl->ffpBillboardVS = nil;
		m_impl->ffpInstancedVS = nil;
		m_impl->ffpVS = nil;
		m_impl->canonicalVS = nil;
		m_impl->shaderLibrary = nil;
		m_impl->commandQueue = nil;
		m_impl->inFlightSemaphore = nil;
		m_impl->metalLayer = nil;

#ifdef SAGE_USE_SDL3
		if (m_impl->embeddedMetalView)
		{
			[m_impl->embeddedMetalView removeFromSuperview];
			m_impl->embeddedMetalView = nil;
		}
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
			m_impl->frameStarted = false;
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
		m_impl->pendingReopenTarget = false;
		m_impl->offscreenDepthCache.clear();
		m_impl->msaaColorTexture = nil;
		m_impl->msaaDepthTexture = nil;
		m_impl->msaaW = 0u;
		m_impl->msaaH = 0u;
		m_impl->msaaSamples = 0u;

		m_impl->swapchain = desc;
		if (!m_impl->swapchain.width) m_impl->swapchain.width = 1024u;
		if (!m_impl->swapchain.height) m_impl->swapchain.height = 768u;
		if (m_impl->metalLayer)
		{
			m_impl->metalLayer.displaySyncEnabled = (desc.presentInterval != 0u) ? YES : NO;
		}
		m_impl->targetWidth = m_impl->swapchain.width;
		m_impl->targetHeight = m_impl->swapchain.height;
		m_impl->refreshDrawableSize();
		m_impl->ensureMainDepthTexture(m_impl->drawablePixW, m_impl->drawablePixH);
		m_impl->currentViewport = { 0u, 0u, m_impl->targetWidth, m_impl->targetHeight, 0.0f, 1.0f };
		m_impl->viewportValid = false;
		return true;
	}
}

RHI::PixelShaderHandle MetalBackend::createPixelShader(const uint32_t *bytecode, uint32_t dwordCount)
{
	@autoreleasepool
	{
		if (!m_impl->deviceReady || !bytecode || !dwordCount)
		{
			return RHI::kInvalidPixelShader;
		}
		std::string msl;
		std::string err;
		if (!translateD3D8PixelShaderToMsl(bytecode, dwordCount, msl, &err))
		{
			fprintf(stderr, "WARNING: MetalBackend::createPixelShader translation failed: %s\n", err.c_str());
			return RHI::kInvalidPixelShader;
		}
		NSString *src = [NSString stringWithUTF8String:msl.c_str()];
		NSError *nsErr = nil;
		id<MTLLibrary> lib = [m_impl->device newLibraryWithSource:src options:nil error:&nsErr];
		if (!lib)
		{
			fprintf(stderr, "WARNING: MetalBackend::createPixelShader compile failed: %s\n",
				nsErr ? [[nsErr localizedDescription] UTF8String] : "unknown");
			return RHI::kInvalidPixelShader;
		}
		id<MTLFunction> fn = [lib newFunctionWithName:@"custom_ps"];
		if (!fn)
		{
			return RHI::kInvalidPixelShader;
		}
		const RHI::PixelShaderHandle handle = m_impl->nextPixelShaderHandle++;
		m_impl->pixelShaders.emplace(handle, MTLCustomPixelShader{ lib, fn });
		return handle;
	}
}

void MetalBackend::destroyPixelShader(RHI::PixelShaderHandle handle)
{
	@autoreleasepool
	{
		const auto it = m_impl->pixelShaders.find(handle);
		if (it == m_impl->pixelShaders.end())
		{
			return;
		}
		for (auto pIt = m_impl->pipelineCache.begin(); pIt != m_impl->pipelineCache.end();)
		{
			if (pIt->first.pixelShader == handle)
			{
				pIt = m_impl->pipelineCache.erase(pIt);
			}
			else
			{
				++pIt;
			}
		}
		m_impl->pixelShaders.erase(it);
	}
}

RHI::VertexShaderHandle MetalBackend::createVertexShader(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount)
{
	@autoreleasepool
	{
		if (!m_impl->deviceReady || !declaration || !function || !declDwordCount || !funcDwordCount)
		{
			return RHI::kInvalidVertexShader;
		}
		std::string msl;
		std::vector<MetalVsInputElement> inputs;
		std::string err;
		if (!translateD3D8VertexShaderToMsl(declaration, declDwordCount, function, funcDwordCount, msl, inputs, &err))
		{
			fprintf(stderr, "WARNING: MetalBackend::createVertexShader translation failed: %s\n", err.c_str());
			return RHI::kInvalidVertexShader;
		}
		NSString *src = [NSString stringWithUTF8String:msl.c_str()];
		NSError *nsErr = nil;
		id<MTLLibrary> lib = [m_impl->device newLibraryWithSource:src options:nil error:&nsErr];
		if (!lib)
		{
			fprintf(stderr, "WARNING: MetalBackend::createVertexShader compile failed: %s\n",
				nsErr ? [[nsErr localizedDescription] UTF8String] : "unknown");
			return RHI::kInvalidVertexShader;
		}
		id<MTLFunction> fn = [lib newFunctionWithName:@"custom_vs"];
		if (!fn)
		{
			return RHI::kInvalidVertexShader;
		}
		const RHI::VertexShaderHandle handle = m_impl->nextVertexShaderHandle++;
		m_impl->vertexShaders.emplace(handle, MTLCustomVertexShader{ lib, fn, std::move(inputs) });
		return handle;
	}
}

void MetalBackend::destroyVertexShader(RHI::VertexShaderHandle handle)
{
	@autoreleasepool
	{
		const auto it = m_impl->vertexShaders.find(handle);
		if (it == m_impl->vertexShaders.end())
		{
			return;
		}
		for (auto pIt = m_impl->pipelineCache.begin(); pIt != m_impl->pipelineCache.end();)
		{
			if (pIt->first.vertexShader == handle)
			{
				pIt = m_impl->pipelineCache.erase(pIt);
			}
			else
			{
				++pIt;
			}
		}
		m_impl->vertexShaders.erase(it);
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
		const bool compressed = isCompressedFormat(desc.format);
		if (compressed && !m_impl->cachedAdapterInfo.supportsBCCompression)
		{
			return RHI::kInvalidTexture;
		}
		const MTLPixelFormat mtlFmt = isDepth
			? MTLPixelFormatDepth32Float_Stencil8
			: toMTLPixelFormat(desc.format);
		if (mtlFmt == MTLPixelFormatInvalid)
		{
			return RHI::kInvalidTexture;
		}

		// GeneralsX @performance Mr. Meeseeks 24/12/2026 Use pooled Shared textures on UMA to eliminate mid-pass blit breaks.
		const bool useShared = !isDepth && !(desc.usage & RHI::GfxTextureUsage_RenderTarget) && !compressed && m_impl->device.hasUnifiedMemory;
		const uint32_t mipLevels = (std::max)(1u, desc.mipLevels);
		MTLTextureDescriptor *texDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:mtlFmt
			width:desc.width
			height:desc.height
			mipmapped:(mipLevels > 1u ? YES : NO)];
		texDesc.mipmapLevelCount = mipLevels;
		texDesc.storageMode = useShared ? MTLStorageModeShared : MTLStorageModePrivate;

		MTLTextureUsage usage = 0u;
		if (desc.usage & RHI::GfxTextureUsage_Sampled)
		{
			usage |= MTLTextureUsageShaderRead;
		}
		if (isDepth || ((desc.usage & RHI::GfxTextureUsage_RenderTarget) && !compressed))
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

		RHI::TextureHandle handle = RHI::kInvalidTexture;
		if (!m_impl->freeTextureHandles.empty())
		{
			handle = m_impl->freeTextureHandles.back();
			m_impl->freeTextureHandles.pop_back();
		}
		else
		{
			handle = static_cast<RHI::TextureHandle>(m_impl->textureSlots.size());
			m_impl->textureSlots.emplace_back();
		}
		MTLTextureResource &res = m_impl->textureSlots[handle];
		res = {};
		res.alive = true;
		res.texture = tex;
		res.desc = desc;
		res.desc.mipLevels = mipLevels;
		res.mtlFormat = mtlFmt;
		res.isShared = useShared;
		if (useShared)
		{
			res.pool.push_back(PooledTexture{ tex, 0u });
			res.activePoolIndex = 0u;
		}
		return handle;
	}
}

void MetalBackend::destroyTexture(RHI::TextureHandle handle)
{
	@autoreleasepool
	{
		MTLTextureResource *res = m_impl->findTexture(handle);
		if (!res)
		{
			return;
		}
		if (m_impl->hasActiveTarget &&
			(m_impl->activeTarget.colorTexture == handle || m_impl->activeTarget.depthTexture == handle))
		{
			m_impl->endActiveEncoder();
		}
		if (m_impl->pendingReopenTarget &&
			(m_impl->savedTarget.colorTexture == handle || m_impl->savedTarget.depthTexture == handle))
		{
			m_impl->pendingReopenTarget = false;
		}
		for (size_t i = 0u; i < m_impl->boundTextures.size(); ++i)
		{
			if (m_impl->boundTextures[i] == res->texture)
			{
				m_impl->boundTextures[i] = nil;
				continue;
			}
			for (const PooledTexture &entry : res->pool)
			{
				if (m_impl->boundTextures[i] == entry.texture)
				{
					m_impl->boundTextures[i] = nil;
					break;
				}
			}
		}
		*res = {};
		m_impl->freeTextureHandles.push_back(handle);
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
		MTLTextureResource *res = m_impl->findTexture(handle);
		if (!res || !res->texture || !data || !width || !height || !rowCount)
		{
			return false;
		}
		if (mipLevel >= res->desc.mipLevels)
		{
			return false;
		}

		if (res->isShared)
		{
			const uint64_t done = m_impl->completedFrameId->load(std::memory_order_acquire);
			const bool currentlyInFlight = (res->activePoolIndex < res->pool.size()) &&
				(res->pool[res->activePoolIndex].lastUsedFrame > done);

			if (!currentlyInFlight)
			{
				[res->texture replaceRegion:MTLRegionMake2D(0, 0, width, height)
					mipmapLevel:mipLevel
					withBytes:data
					bytesPerRow:rowPitch];
				return true;
			}

			if (res->desc.mipLevels == 1u && mipLevel == 0u)
			{
				size_t chosenIdx = res->pool.size();
				for (size_t i = 0u; i < res->pool.size(); ++i)
				{
					if (res->pool[i].lastUsedFrame <= done)
					{
						chosenIdx = i;
						break;
					}
				}

				if (res->pool.size() > kMaxDynamicPoolEntries)
				{
					for (size_t i = res->pool.size(); i > 0u;)
					{
						--i;
						if (i != res->activePoolIndex && i != chosenIdx &&
							res->pool[i].lastUsedFrame + 8u < m_impl->currentFrameId &&
							res->pool[i].lastUsedFrame <= done)
						{
							if (chosenIdx != res->pool.size() && chosenIdx > i)
							{
								--chosenIdx;
							}
							if (res->activePoolIndex > i)
							{
								--res->activePoolIndex;
							}
							res->pool.erase(res->pool.begin() + static_cast<ptrdiff_t>(i));
						}
					}
				}

				id<MTLTexture> chosen = nil;
				if (chosenIdx < res->pool.size())
				{
					chosen = res->pool[chosenIdx].texture;
				}
				else
				{
					MTLTextureDescriptor *texDesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:res->mtlFormat
						width:res->desc.width
						height:res->desc.height
						mipmapped:NO];
					texDesc.mipmapLevelCount = 1u;
					texDesc.storageMode = MTLStorageModeShared;
					texDesc.usage = MTLTextureUsageShaderRead;
					chosen = [m_impl->device newTextureWithDescriptor:texDesc];
					if (chosen)
					{
						res->pool.push_back(PooledTexture{ chosen, 0u });
						chosenIdx = res->pool.size() - 1u;
					}
				}

				if (chosen)
				{
					[chosen replaceRegion:MTLRegionMake2D(0, 0, width, height)
						mipmapLevel:0
						withBytes:data
						bytesPerRow:rowPitch];
					if (chosen != res->texture)
					{
						for (size_t s = 0u; s < m_impl->boundTextures.size(); ++s)
						{
							if (m_impl->boundTextures[s] == res->texture)
							{
								m_impl->boundTextures[s] = nil;
							}
						}
					}
					res->texture = chosen;
					res->activePoolIndex = chosenIdx;
					return true;
				}
			}
		}

		return m_impl->uploadBytesToPrivateTexture(res->texture, mipLevel, width, height, data, rowPitch, rowCount);
	}
}

bool MetalBackend::copyTexture(
	RHI::TextureHandle src,
	uint32_t srcMip,
	const RHI::GfxRect *srcRect,
	RHI::TextureHandle dst,
	uint32_t dstMip,
	uint32_t dstX,
	uint32_t dstY)
{
	@autoreleasepool
	{
		if (!m_impl->deviceReady || dst == RHI::kInvalidTexture)
		{
			return false;
		}
		MTLTextureResource *dstRes = m_impl->findTexture(dst);
		if (!dstRes || !dstRes->texture || dstMip >= dstRes->desc.mipLevels)
		{
			return false;
		}

		id<MTLTexture> srcTex = nil;
		uint32_t srcW = 0u;
		uint32_t srcH = 0u;
		if (src == RHI::kInvalidTexture)
		{
			m_impl->endActiveEncoder();
			m_impl->pendingReopenTarget = false;
			if (!m_impl->currentDrawable || !m_impl->currentDrawable.texture)
			{
				return false;
			}
			srcTex = m_impl->currentDrawable.texture;
			srcMip = 0u;
			srcW = static_cast<uint32_t>(srcTex.width);
			srcH = static_cast<uint32_t>(srcTex.height);
		}
		else
		{
			MTLTextureResource *srcRes = m_impl->findTexture(src);
			if (!srcRes || !srcRes->texture || srcMip >= srcRes->desc.mipLevels)
			{
				return false;
			}
			srcTex = srcRes->texture;
			srcW = (std::max)(1u, srcRes->desc.width >> srcMip);
			srcH = (std::max)(1u, srcRes->desc.height >> srcMip);
		}

		id<MTLTexture> dstTex = dstRes->texture;
		const uint32_t dstW = (std::max)(1u, dstRes->desc.width >> dstMip);
		const uint32_t dstH = (std::max)(1u, dstRes->desc.height >> dstMip);

		const uint32_t left = srcRect ? (std::min)(srcRect->left, srcW) : 0u;
		const uint32_t top = srcRect ? (std::min)(srcRect->top, srcH) : 0u;
		const uint32_t right = srcRect ? (std::min)(srcRect->right, srcW) : srcW;
		const uint32_t bottom = srcRect ? (std::min)(srcRect->bottom, srcH) : srcH;
		if (right <= left || bottom <= top)
		{
			return false;
		}

		const uint32_t copyW = (std::min)(right - left, dstW > dstX ? dstW - dstX : 0u);
		const uint32_t copyH = (std::min)(bottom - top, dstH > dstY ? dstH - dstY : 0u);
		if (!copyW || !copyH)
		{
			return false;
		}

		m_impl->pauseEncoderForBlitIfNeeded();

		id<MTLCommandBuffer> cmdBuf = m_impl->currentCommandBuffer;
		bool temporaryCmdBuf = false;
		if (!cmdBuf)
		{
			cmdBuf = [m_impl->commandQueue commandBuffer];
			temporaryCmdBuf = true;
		}
		if (!cmdBuf)
		{
			return false;
		}

		if (srcTex.pixelFormat == dstTex.pixelFormat && srcTex.sampleCount == 1u && dstTex.sampleCount == 1u)
		{
			id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
			if (!blit)
			{
				return false;
			}
			[blit copyFromTexture:srcTex
				sourceSlice:0
				sourceLevel:srcMip
				sourceOrigin:MTLOriginMake(left, top, 0)
				sourceSize:MTLSizeMake(copyW, copyH, 1)
				toTexture:dstTex
				destinationSlice:0
				destinationLevel:dstMip
				destinationOrigin:MTLOriginMake(dstX, dstY, 0)];
			[blit endEncoding];
		}
		else
		{
			// Pixel format mismatch (e.g. BGRA8Unorm drawable -> RGBA8Unorm RT): GPU render-quad blit
			MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
			rpd.colorAttachments[0].texture = dstTex;
			rpd.colorAttachments[0].level = dstMip;
			rpd.colorAttachments[0].loadAction = MTLLoadActionLoad;
			rpd.colorAttachments[0].storeAction = MTLStoreActionStore;

			id<MTLRenderCommandEncoder> enc = [cmdBuf renderCommandEncoderWithDescriptor:rpd];
			if (!enc)
			{
				return false;
			}
			PipelineKey key;
			key.isFfp = false;
			key.colorFormat = static_cast<uint32_t>(dstTex.pixelFormat);
			key.depthFormat = static_cast<uint32_t>(MTLPixelFormatInvalid);
			key.sampleCount = 1u;
			key.colorWriteMask = RHI::GfxColorWrite_All;
			id<MTLRenderPipelineState> pso = m_impl->getOrCreatePipeline(key);
			if (!pso)
			{
				[enc endEncoding];
				return false;
			}
			[enc setRenderPipelineState:pso];
			[enc setCullMode:MTLCullModeNone];
			[enc setViewport:MTLViewport{
				static_cast<double>(dstX),
				static_cast<double>(dstY),
				static_cast<double>(copyW),
				static_cast<double>(copyH),
				0.0,
				1.0
			}];

			const float u0 = static_cast<float>(left) / static_cast<float>(srcW);
			const float v0 = static_cast<float>(top) / static_cast<float>(srcH);
			const float u1 = static_cast<float>(left + copyW) / static_cast<float>(srcW);
			const float v1 = static_cast<float>(top + copyH) / static_cast<float>(srcH);
			std::array<RHI::GfxCanonicalVertex, 4> quad = {};
			const float xs[4] = { -1.0f, 1.0f, -1.0f, 1.0f };
			const float ys[4] = {  1.0f, 1.0f, -1.0f, -1.0f };
			const float us[4] = { u0, u1, u0, u1 };
			const float vs[4] = { v0, v0, v1, v1 };
			for (int i = 0; i < 4; ++i)
			{
				quad[i].position[0] = xs[i];
				quad[i].position[1] = ys[i];
				quad[i].position[2] = 0.0f;
				quad[i].position[3] = 1.0f;
				quad[i].color[0] = 1.0f;
				quad[i].color[1] = 1.0f;
				quad[i].color[2] = 1.0f;
				quad[i].color[3] = 1.0f;
				quad[i].uv[0][0] = us[i];
				quad[i].uv[0][1] = vs[i];
				quad[i].fog = 1.0f;
			}
			RHI::GfxDrawBindings quadBind;
			quadBind.uniforms.colorOp0 = 2u;   // SELECTARG1
			quadBind.uniforms.colorArg10 = 2u; // TEXTURE
			quadBind.uniforms.alphaOp0 = 2u;
			quadBind.uniforms.alphaArg10 = 2u;
			quadBind.uniforms.colorOp1 = 1u;
			quadBind.uniforms.alphaOp1 = 1u;
			const MetalCombinerUniformBlock cb = packMetalCombinerUniformBlock(quadBind, false);

			RHI::GfxSamplerState pointSamp;
			uint64_t sKey = 0u;
			id<MTLSamplerState> mtlSamp = m_impl->getOrCreateSampler(pointSamp, sKey);
			[enc setVertexBytes:quad.data() length:sizeof(quad) atIndex:0];
			[enc setFragmentTexture:srcTex atIndex:0];
			[enc setFragmentTexture:m_impl->whiteTexture atIndex:4];
			[enc setFragmentSamplerState:mtlSamp atIndex:0];
			[enc setFragmentBytes:&cb length:sizeof(cb) atIndex:0];
			[enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
			[enc endEncoding];
		}

		if (temporaryCmdBuf)
		{
			[cmdBuf commit];
		}
		return true;
	}
}

bool MetalBackend::readbackTexture(
	RHI::TextureHandle src,
	uint32_t srcMip,
	const RHI::GfxRect *srcRect,
	uint8_t *outBuffer,
	uint32_t outRowPitch)
{
	@autoreleasepool
	{
		if (!m_impl->deviceReady || !outBuffer || !outRowPitch)
		{
			return false;
		}

		m_impl->endActiveEncoder();
		m_impl->pendingReopenTarget = false;

		id<MTLTexture> srcTex = nil;
		uint32_t texW = 0u;
		uint32_t texH = 0u;
		if (src == RHI::kInvalidTexture)
		{
			if (!m_impl->currentDrawable || !m_impl->currentDrawable.texture)
			{
				return false;
			}
			srcTex = m_impl->currentDrawable.texture;
			srcMip = 0u;
			texW = static_cast<uint32_t>(srcTex.width);
			texH = static_cast<uint32_t>(srcTex.height);
		}
		else
		{
			MTLTextureResource *srcRes = m_impl->findTexture(src);
			if (!srcRes || !srcRes->texture || srcMip >= srcRes->desc.mipLevels)
			{
				return false;
			}
			srcTex = srcRes->texture;
			texW = (std::max)(1u, srcRes->desc.width >> srcMip);
			texH = (std::max)(1u, srcRes->desc.height >> srcMip);
		}

		if (srcTex.sampleCount > 1u)
		{
			return false;
		}

		const uint32_t left = srcRect ? (std::min)(srcRect->left, texW) : 0u;
		const uint32_t top = srcRect ? (std::min)(srcRect->top, texH) : 0u;
		const uint32_t right = srcRect ? (std::min)(srcRect->right, texW) : texW;
		const uint32_t bottom = srcRect ? (std::min)(srcRect->bottom, texH) : texH;
		if (right <= left || bottom <= top)
		{
			return false;
		}

		const uint32_t copyW = right - left;
		const uint32_t copyH = bottom - top;
		const uint32_t rowBytes = copyW * 4u;
		if (outRowPitch < rowBytes)
		{
			return false;
		}

		const uint32_t alignedRowPitch = ((rowBytes + 255u) / 256u) * 256u;
		const size_t bufSize = static_cast<size_t>(alignedRowPitch) * copyH;
		id<MTLBuffer> readbackBuf = [m_impl->device newBufferWithLength:bufSize options:MTLResourceStorageModeShared];
		if (!readbackBuf)
		{
			return false;
		}

		if (m_impl->currentCommandBuffer)
		{
			id<MTLBlitCommandEncoder> blit = [m_impl->currentCommandBuffer blitCommandEncoder];
			if (!blit)
			{
				return false;
			}
			[blit copyFromTexture:srcTex
				sourceSlice:0
				sourceLevel:srcMip
				sourceOrigin:MTLOriginMake(left, top, 0)
				sourceSize:MTLSizeMake(copyW, copyH, 1)
				toBuffer:readbackBuf
				destinationOffset:0
				destinationBytesPerRow:alignedRowPitch
				destinationBytesPerImage:bufSize];
			[blit endEncoding];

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
			[m_impl->currentCommandBuffer waitUntilCompleted];
			m_impl->lastSubmittedCommandBuffer = nil;
			m_impl->currentCommandBuffer = nil;
			m_impl->currentDrawable = nil;
			m_impl->frameStarted = false;
			m_impl->frameIndex = (m_impl->frameIndex + 1u) % kFramesInFlight;
			++m_impl->currentFrameId;
		}
		else
		{
			if (m_impl->lastSubmittedCommandBuffer)
			{
				[m_impl->lastSubmittedCommandBuffer waitUntilCompleted];
			}
			id<MTLCommandBuffer> cmdBuf = [m_impl->commandQueue commandBuffer];
			if (!cmdBuf)
			{
				return false;
			}
			id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
			if (!blit)
			{
				return false;
			}
			[blit copyFromTexture:srcTex
				sourceSlice:0
				sourceLevel:srcMip
				sourceOrigin:MTLOriginMake(left, top, 0)
				sourceSize:MTLSizeMake(copyW, copyH, 1)
				toBuffer:readbackBuf
				destinationOffset:0
				destinationBytesPerRow:alignedRowPitch
				destinationBytesPerImage:bufSize];
			[blit endEncoding];
			[cmdBuf commit];
			[cmdBuf waitUntilCompleted];
		}

		const bool isBgra = (srcTex.pixelFormat == MTLPixelFormatBGRA8Unorm);
		const uint8_t *mapped = static_cast<const uint8_t *>([readbackBuf contents]);
		for (uint32_t y = 0u; y < copyH; ++y)
		{
			const uint8_t *srcRow = mapped + static_cast<size_t>(y) * alignedRowPitch;
			uint8_t *dstRow = outBuffer + static_cast<size_t>(y) * outRowPitch;
			if (!isBgra)
			{
				std::memcpy(dstRow, srcRow, rowBytes);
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
		return true;
	}
}

void MetalBackend::setGammaRamp(const uint16_t red[256], const uint16_t green[256], const uint16_t blue[256])
{
	@autoreleasepool
	{
		if (!m_impl->deviceReady || !m_impl->gammaTexture || !red || !green || !blue)
		{
			return;
		}
		std::array<uint8_t, 256u * 4u> lut = {};
		bool isIdentity = true;
		for (uint32_t i = 0u; i < 256u; ++i)
		{
			const uint8_t r = static_cast<uint8_t>(red[i] >> 8);
			const uint8_t g = static_cast<uint8_t>(green[i] >> 8);
			const uint8_t b = static_cast<uint8_t>(blue[i] >> 8);
			lut[i * 4u + 0u] = r;
			lut[i * 4u + 1u] = g;
			lut[i * 4u + 2u] = b;
			lut[i * 4u + 3u] = 255u;
			if (r != i || g != i || b != i)
			{
				isIdentity = false;
			}
		}
		m_impl->gammaEnabled = !isIdentity;
		m_impl->uploadBytesToPrivateTexture(m_impl->gammaTexture, 0u, 256u, 1u, lut.data(), 256u * 4u, 1u);
		m_impl->hasLastCombinerBlock = false;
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
		// GeneralsX @performance Mr. Meeseeks 24/12/2026 Use Shared storage on UMA (Apple Silicon) to avoid staging blits and pass breaks on Static buffer updates.
		const bool isDynamic = (desc.usage == RHI::GfxBufferUsage::Dynamic);
		const bool usePrivate = !isDynamic && !m_impl->device.hasUnifiedMemory;
		const MTLResourceOptions opts = usePrivate ? MTLResourceStorageModePrivate : MTLResourceStorageModeShared;
		id<MTLBuffer> buf = [m_impl->device newBufferWithLength:desc.sizeBytes options:opts];
		if (!buf)
		{
			return RHI::kInvalidBuffer;
		}
		RHI::BufferHandle handle = RHI::kInvalidBuffer;
		if (!m_impl->freeBufferHandles.empty())
		{
			handle = m_impl->freeBufferHandles.back();
			m_impl->freeBufferHandles.pop_back();
		}
		else
		{
			handle = static_cast<RHI::BufferHandle>(m_impl->bufferSlots.size());
			m_impl->bufferSlots.emplace_back();
		}
		MTLBufferResource &res = m_impl->bufferSlots[handle];
		res = {};
		res.alive = true;
		res.buffer = buf;
		res.desc = desc;
		res.isPrivate = usePrivate;
		res.pool.push_back(PooledBuffer{ buf, 0u });
		res.activePoolIndex = 0u;
		return handle;
	}
}

void MetalBackend::destroyBuffer(RHI::BufferHandle handle)
{
	@autoreleasepool
	{
		MTLBufferResource *res = m_impl->findBuffer(handle);
		if (!res)
		{
			return;
		}
		for (const PooledBuffer &entry : res->pool)
		{
			if (m_impl->boundVertexBuffer == entry.buffer)
			{
				m_impl->boundVertexBuffer = nil;
				break;
			}
		}
		*res = {};
		m_impl->freeBufferHandles.push_back(handle);
	}
}

bool MetalBackend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Drain ARC autoreleased MTLBuffer retainers from -[MTLBuffer contents] (issue #543).
	@autoreleasepool
	{
		MTLBufferResource *resPtr = m_impl->findBuffer(handle);
		if (!resPtr || !resPtr->buffer || !data || !sizeBytes)
		{
			return false;
		}
		MTLBufferResource &res = *resPtr;
		if (static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
		{
			return false;
		}

		if (res.isPrivate)
		{
			id<MTLBuffer> staging = [m_impl->device newBufferWithBytes:data length:sizeBytes options:MTLResourceStorageModeShared];
			if (!staging)
			{
				return false;
			}
			m_impl->pauseEncoderForBlitIfNeeded();
			id<MTLCommandBuffer> cmdBuf = m_impl->currentCommandBuffer;
			bool temporaryCmdBuf = false;
			if (!cmdBuf)
			{
				cmdBuf = [m_impl->commandQueue commandBuffer];
				temporaryCmdBuf = true;
			}
			if (!cmdBuf)
			{
				return false;
			}
			id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
			if (!blit)
			{
				return false;
			}
			[blit copyFromBuffer:staging sourceOffset:0 toBuffer:res.buffer destinationOffset:offsetBytes size:sizeBytes];
			[blit endEncoding];
			if (temporaryCmdBuf)
			{
				[cmdBuf addCompletedHandler:^(id<MTLCommandBuffer>) {
					(void)staging;
				}];
				[cmdBuf commit];
			}
			else
			{
				m_impl->frameRings[m_impl->frameIndex].transientBuffers.push_back(staging);
			}
			return true;
		}

		const uint64_t done = m_impl->completedFrameId->load(std::memory_order_acquire);
		const bool currentlyInFlight = (res.activePoolIndex < res.pool.size()) &&
			(res.pool[res.activePoolIndex].lastUsedFrame > done);

		if (mode == RHI::GfxBufferUpdateMode::Discard ||
			(mode == RHI::GfxBufferUpdateMode::Default && currentlyInFlight && offsetBytes == 0u && sizeBytes == res.desc.sizeBytes))
		{
			size_t chosenIdx = res.pool.size();
			for (size_t i = 0u; i < res.pool.size(); ++i)
			{
				if (res.pool[i].lastUsedFrame <= done)
				{
					chosenIdx = i;
					break;
				}
			}

			// Trim stale pooled buffers beyond kMaxDynamicPoolEntries when idle
			m_impl->trimDynamicBufferPool(res, done, chosenIdx);

			id<MTLBuffer> chosen = nil;
			if (chosenIdx < res.pool.size())
			{
				chosen = res.pool[chosenIdx].buffer;
			}
			else
			{
				chosen = [m_impl->device newBufferWithLength:res.desc.sizeBytes options:MTLResourceStorageModeShared];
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

		if (mode == RHI::GfxBufferUpdateMode::Default && currentlyInFlight)
		{
			// GeneralsX @performance Mr. Meeseeks 24/12/2026 Use pooled copy-on-write for partial updates <= 2 MB to avoid mid-pass blits.
			constexpr uint32_t kMaxCowBytes = 2u * 1024u * 1024u;
			if (res.desc.sizeBytes <= kMaxCowBytes)
			{
				size_t chosenIdx = res.pool.size();
				for (size_t i = 0u; i < res.pool.size(); ++i)
				{
					if (res.pool[i].lastUsedFrame <= done)
					{
						chosenIdx = i;
						break;
					}
				}

				m_impl->trimDynamicBufferPool(res, done, chosenIdx);

				id<MTLBuffer> chosen = nil;
				if (chosenIdx < res.pool.size())
				{
					chosen = res.pool[chosenIdx].buffer;
				}
				else
				{
					chosen = [m_impl->device newBufferWithLength:res.desc.sizeBytes options:MTLResourceStorageModeShared];
					if (chosen)
					{
						res.pool.push_back(PooledBuffer{ chosen, 0u });
						chosenIdx = res.pool.size() - 1u;
					}
				}

				if (chosen)
				{
					uint8_t *dstBytes = static_cast<uint8_t *>([chosen contents]);
					const uint8_t *srcBytes = static_cast<const uint8_t *>([res.buffer contents]);
					std::memcpy(dstBytes, srcBytes, res.desc.sizeBytes);
					std::memcpy(dstBytes + offsetBytes, data, sizeBytes);
					res.pool[chosenIdx].lastUsedFrame = m_impl->currentFrameId;
					if (chosen != res.buffer && m_impl->boundVertexBuffer == res.buffer)
					{
						m_impl->boundVertexBuffer = nil;
					}
					res.buffer = chosen;
					res.activePoolIndex = chosenIdx;
					return true;
				}
			}

			// Partial overwrite fallback on large (> 2 MB) or allocation-failed in-flight buffer: stage via blit
			id<MTLBuffer> staging = [m_impl->device newBufferWithBytes:data length:sizeBytes options:MTLResourceStorageModeShared];
			if (staging)
			{
				m_impl->pauseEncoderForBlitIfNeeded();
				id<MTLCommandBuffer> cmdBuf = m_impl->currentCommandBuffer ? m_impl->currentCommandBuffer : [m_impl->commandQueue commandBuffer];
				if (cmdBuf)
				{
					id<MTLBlitCommandEncoder> blit = [cmdBuf blitCommandEncoder];
					if (blit)
					{
						[blit copyFromBuffer:staging sourceOffset:0 toBuffer:res.buffer destinationOffset:offsetBytes size:sizeBytes];
						[blit endEncoding];
						if (cmdBuf == m_impl->currentCommandBuffer)
						{
							m_impl->frameRings[m_impl->frameIndex].transientBuffers.push_back(staging);
						}
						else
						{
							[cmdBuf addCompletedHandler:^(id<MTLCommandBuffer>) { (void)staging; }];
							[cmdBuf commit];
						}
						return true;
					}
				}
			}
		}

		std::memcpy(static_cast<uint8_t *>([res.buffer contents]) + offsetBytes, data, sizeBytes);
		if (res.activePoolIndex < res.pool.size())
		{
			res.pool[res.activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
		}
		return true;
	}
}

void *MetalBackend::mapBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Drain ARC autoreleased MTLBuffer retainers from -[MTLBuffer contents] (issue #543).
	@autoreleasepool
	{
		MTLBufferResource *resPtr = m_impl->findBuffer(handle);
		if (!resPtr || !resPtr->buffer || !sizeBytes || resPtr->isPrivate || resPtr->mapped)
		{
			return nullptr;
		}
		MTLBufferResource &res = *resPtr;
		if (static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
		{
			return nullptr;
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
			m_impl->trimDynamicBufferPool(res, done, chosenIdx);
			id<MTLBuffer> chosen = nil;
			if (chosenIdx < res.pool.size())
			{
				chosen = res.pool[chosenIdx].buffer;
			}
			else
			{
				chosen = [m_impl->device newBufferWithLength:res.desc.sizeBytes options:MTLResourceStorageModeShared];
				if (!chosen)
				{
					return nullptr;
				}
				res.pool.push_back(PooledBuffer{ chosen, 0u });
				chosenIdx = res.pool.size() - 1u;
			}
			if (chosen != res.buffer && m_impl->boundVertexBuffer == res.buffer)
			{
				m_impl->boundVertexBuffer = nil;
			}
			res.buffer = chosen;
			res.activePoolIndex = chosenIdx;
		}

		res.mapped = true;
		if (res.activePoolIndex < res.pool.size())
		{
			res.pool[res.activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
		}
		return static_cast<uint8_t *>([res.buffer contents]) + offsetBytes;
	}
}

void MetalBackend::unmapBuffer(RHI::BufferHandle handle)
{
	MTLBufferResource *res = m_impl->findBuffer(handle);
	if (res)
	{
		res->mapped = false;
	}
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
	m_impl->pendingReopenTarget = false;

	uint32_t logicalW = m_impl->swapchain.width ? m_impl->swapchain.width : 1024u;
	uint32_t logicalH = m_impl->swapchain.height ? m_impl->swapchain.height : 768u;
	if (target.colorTexture != RHI::kInvalidTexture)
	{
		MTLTextureResource *colorRes = m_impl->findTexture(target.colorTexture);
		if (!colorRes || !colorRes->texture)
		{
			return false;
		}
		logicalW = (std::max)(1u, colorRes->desc.width >> target.colorMipLevel);
		logicalH = (std::max)(1u, colorRes->desc.height >> target.colorMipLevel);
	}

	const bool isPartialRectClear = (clear.flags != RHI::GfxClear_None) && (clear.rectCount > 0u);
	const bool isSubViewportClear = (clear.flags != RHI::GfxClear_None) && !isPartialRectClear &&
		(viewport.x > 0u || viewport.y > 0u || viewport.width < logicalW || viewport.height < logicalH);
	const bool needsInPassQuadClear = isPartialRectClear || isSubViewportClear;

	const bool sameTargetAlreadyOpen = m_impl->frameStarted && m_impl->hasActiveTarget && m_impl->currentEncoder &&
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

	@autoreleasepool
	{
		bool acquiredSemThisCall = false;
		if (!m_impl->frameStarted)
		{
			{
				// GeneralsX @performance Mr. Meeseeks 26/12/2026 Attribute GPU in-flight semaphore wait to present_ms (matching Vulkan vkWaitForFences).
				GeneralsX::Diagnostics::PerfStats::ScopedTimer semTimer(&GeneralsX::Diagnostics::PerfStats::addPresentUs);
				dispatch_semaphore_wait(m_impl->inFlightSemaphore, DISPATCH_TIME_FOREVER);
			}
			acquiredSemThisCall = true;
			FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
			ring.uniformOffset = 0u;
			ring.canonicalOffset = 0u;
			ring.overflowUniformBuffers.clear();
			ring.overflowCanonicalBuffers.clear();
			ring.transientBuffers.clear();

			m_impl->currentCommandBuffer = [m_impl->commandQueue commandBuffer];
			if (!m_impl->currentCommandBuffer)
			{
				dispatch_semaphore_signal(m_impl->inFlightSemaphore);
				m_impl->setError("Failed to allocate MTLCommandBuffer");
				return false;
			}
			m_impl->frameStarted = true;
			m_impl->onscreenClearedThisFrame = false;
			m_impl->onscreenDepthClearedThisFrame = false;
			m_impl->hasActiveTarget = false;
			m_impl->viewportValid = false;
		}

		if (!sameTargetAlreadyOpen || !needsInPassQuadClear)
		{
			if (!sameTargetAlreadyOpen || clear.flags != RHI::GfxClear_None)
			{
				m_impl->endActiveEncoder();

				MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
				id<MTLTexture> colorTex = nil;
				id<MTLTexture> resolveTex = nil;
				uint32_t colorLevel = 0u;
				id<MTLTexture> depthTex = nil;
				uint32_t depthLevel = 0u;
				uint8_t sampleCount = 1u;

				const bool isOffscreen = (target.colorTexture != RHI::kInvalidTexture);
				if (isOffscreen)
				{
					MTLTextureResource *colorRes = m_impl->findTexture(target.colorTexture);
					if (!colorRes || !colorRes->texture)
					{
						return false;
					}
					colorTex = colorRes->texture;
					colorLevel = target.colorMipLevel;
					m_impl->activeColorFormat = colorRes->mtlFormat;
					m_impl->targetWidth = (std::max)(1u, colorRes->desc.width >> colorLevel);
					m_impl->targetHeight = (std::max)(1u, colorRes->desc.height >> colorLevel);

					if (target.depthTexture != RHI::kInvalidTexture)
					{
						MTLTextureResource *depthRes = m_impl->findTexture(target.depthTexture);
						if (depthRes && depthRes->texture)
						{
							const uint32_t dw = (std::max)(1u, depthRes->desc.width >> target.depthMipLevel);
							const uint32_t dh = (std::max)(1u, depthRes->desc.height >> target.depthMipLevel);
							if (dw >= m_impl->targetWidth && dh >= m_impl->targetHeight)
							{
								depthTex = depthRes->texture;
								depthLevel = target.depthMipLevel;
							}
						}
					}
					if (!depthTex && target.useDefaultDepth)
					{
						depthTex = m_impl->ensureOffscreenDepthTexture(m_impl->targetWidth, m_impl->targetHeight, 1u);
						depthLevel = 0u;
					}
					m_impl->activeDepthFormat = depthTex ? MTLPixelFormatDepth32Float_Stencil8 : MTLPixelFormatInvalid;
					m_impl->activeSampleCount = 1u;
				}
				else
				{
					if (!m_impl->currentDrawable)
					{
						m_impl->refreshDrawableSize();
						{
							// GeneralsX @performance Mr. Meeseeks 24/12/2026 Attribute swapchain drawable acquisition (VSync wait) to present_ms
							GeneralsX::Diagnostics::PerfStats::ScopedTimer drawableTimer(&GeneralsX::Diagnostics::PerfStats::addPresentUs);
							m_impl->currentDrawable = [m_impl->metalLayer nextDrawable];
						}
						if (!m_impl->currentDrawable)
						{
							if (acquiredSemThisCall)
							{
								m_impl->currentCommandBuffer = nil;
								m_impl->frameStarted = false;
								dispatch_semaphore_signal(m_impl->inFlightSemaphore);
							}
							return false;
						}
					}
					id<MTLTexture> drawableTex = m_impl->currentDrawable.texture;
					const uint32_t pixW = static_cast<uint32_t>(drawableTex.width);
					const uint32_t pixH = static_cast<uint32_t>(drawableTex.height);
					m_impl->drawablePixW = pixW;
					m_impl->drawablePixH = pixH;
					m_impl->activeColorFormat = m_impl->metalLayer.pixelFormat;
					m_impl->targetWidth = m_impl->swapchain.width ? m_impl->swapchain.width : 1024u;
					m_impl->targetHeight = m_impl->swapchain.height ? m_impl->swapchain.height : 768u;

					const bool wantsMsaa4x = (m_impl->swapchain.sampleCount >= 4u) &&
						m_impl->cachedAdapterInfo.supportsMSAA4x &&
						(target.depthTexture == RHI::kInvalidTexture);

					if (wantsMsaa4x && m_impl->ensureMsaaTargets(pixW, pixH, 4u))
					{
						colorTex = m_impl->msaaColorTexture;
						resolveTex = drawableTex;
						depthTex = m_impl->msaaDepthTexture;
						sampleCount = 4u;
					}
					else
					{
						colorTex = drawableTex;
						if (target.depthTexture != RHI::kInvalidTexture)
						{
							MTLTextureResource *depthRes = m_impl->findTexture(target.depthTexture);
							if (depthRes && depthRes->texture &&
								depthRes->texture.width >= pixW && depthRes->texture.height >= pixH)
							{
								depthTex = depthRes->texture;
								depthLevel = target.depthMipLevel;
							}
						}
						if (!depthTex && target.useDefaultDepth)
						{
							depthTex = m_impl->ensureMainDepthTexture(pixW, pixH);
							depthLevel = 0u;
						}
					}
					m_impl->activeDepthFormat = depthTex ? MTLPixelFormatDepth32Float_Stencil8 : MTLPixelFormatInvalid;
					m_impl->activeSampleCount = sampleCount;
				}

				const uint32_t loadActionFlags = needsInPassQuadClear ? RHI::GfxClear_None : clear.flags;
				rpd.colorAttachments[0].texture = colorTex;
				rpd.colorAttachments[0].level = colorLevel;
				if (resolveTex)
				{
					rpd.colorAttachments[0].resolveTexture = resolveTex;
					// GeneralsX @bugfix khiziresmars 20/12/2026 Keep the multisample contents as well as resolving them.
					// The frame's pass is closed and reopened with MTLLoadActionLoad around in-frame uploads, blits and
					// target switches; with resolve-only the reopened pass loaded undefined MSAA contents and its resolve
					// overwrote everything drawn earlier in the frame.
					rpd.colorAttachments[0].storeAction = MTLStoreActionStoreAndMultisampleResolve;
				}
				else
				{
					rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
				}

				if (loadActionFlags & RHI::GfxClear_Color)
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
					// P0 fix: capture initial depth/stencil clear need BEFORE mutating flag
					const bool needInitialDepthClear = !isOffscreen && !m_impl->onscreenDepthClearedThisFrame;
					if (!isOffscreen)
					{
						m_impl->onscreenDepthClearedThisFrame = true;
					}

					rpd.depthAttachment.texture = depthTex;
					rpd.depthAttachment.level = depthLevel;
					rpd.depthAttachment.storeAction = MTLStoreActionStore;
					if (loadActionFlags & RHI::GfxClear_Depth)
					{
						rpd.depthAttachment.loadAction = MTLLoadActionClear;
						rpd.depthAttachment.clearDepth = static_cast<double>(clear.depth);
					}
					else if (needInitialDepthClear)
					{
						rpd.depthAttachment.loadAction = MTLLoadActionClear;
						rpd.depthAttachment.clearDepth = 1.0;
					}
					else
					{
						rpd.depthAttachment.loadAction = MTLLoadActionLoad;
					}

					rpd.stencilAttachment.texture = depthTex;
					rpd.stencilAttachment.level = depthLevel;
					rpd.stencilAttachment.storeAction = MTLStoreActionStore;
					if (loadActionFlags & RHI::GfxClear_Stencil)
					{
						rpd.stencilAttachment.loadAction = MTLLoadActionClear;
						rpd.stencilAttachment.clearStencil = clear.stencil;
					}
					else if (needInitialDepthClear)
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
			}
		}

		m_impl->applyViewportScaled(viewport);

		if (needsInPassQuadClear && m_impl->currentEncoder)
		{
			const uint32_t tgtLogW = m_impl->targetWidth ? m_impl->targetWidth : 1u;
			const uint32_t tgtLogH = m_impl->targetHeight ? m_impl->targetHeight : 1u;
			const uint32_t pixW = (target.colorTexture != RHI::kInvalidTexture) ? tgtLogW : (m_impl->drawablePixW ? m_impl->drawablePixW : tgtLogW);
			const uint32_t pixH = (target.colorTexture != RHI::kInvalidTexture) ? tgtLogH : (m_impl->drawablePixH ? m_impl->drawablePixH : tgtLogH);
			const double sx = static_cast<double>(pixW) / static_cast<double>(tgtLogW);
			const double sy = static_cast<double>(pixH) / static_cast<double>(tgtLogH);

			RHI::GfxPipelineState clearPipe;
			clearPipe.topology = RHI::GfxPrimitiveTopology::TriangleStrip;
			clearPipe.alphaBlendEnable = false;
			clearPipe.colorWriteMask = (clear.flags & RHI::GfxClear_Color) != 0u ? RHI::GfxColorWrite_All : 0u;
			clearPipe.depthTestEnable = (m_impl->activeDepthFormat != MTLPixelFormatInvalid) &&
				((clear.flags & (RHI::GfxClear_Depth | RHI::GfxClear_Stencil)) != 0u);
			clearPipe.depthWriteEnable = (m_impl->activeDepthFormat != MTLPixelFormatInvalid) &&
				((clear.flags & RHI::GfxClear_Depth) != 0u);
			clearPipe.depthFunc = RHI::GfxCompareFunc::Always;
			clearPipe.cullMode = RHI::GfxCullMode::None;
			clearPipe.stencilEnable = (m_impl->activeDepthFormat != MTLPixelFormatInvalid) &&
				((clear.flags & RHI::GfxClear_Stencil) != 0u);
			clearPipe.stencilFunc = RHI::GfxCompareFunc::Always;
			clearPipe.stencilFail = RHI::GfxStencilOp::Keep;
			clearPipe.stencilDepthFail = RHI::GfxStencilOp::Keep;
			clearPipe.stencilPass = RHI::GfxStencilOp::Replace;
			clearPipe.stencilReadMask = 0xffu;
			clearPipe.stencilWriteMask = 0xffu;
			clearPipe.stencilRef = clear.stencil & 0xffu;

			RHI::GfxDrawBindings clearBind;
			clearBind.uniforms.colorOp0 = 2u;   // D3DTOP_SELECTARG1
			clearBind.uniforms.colorArg10 = 0u; // D3DTA_DIFFUSE
			clearBind.uniforms.alphaOp0 = 2u;
			clearBind.uniforms.alphaArg10 = 0u;
			clearBind.uniforms.colorOp1 = 1u;   // D3DTOP_DISABLE
			clearBind.uniforms.alphaOp1 = 1u;

			std::array<RHI::GfxCanonicalVertex, 4> quad = {};
			const float xs[4] = { -1.0f, 1.0f, -1.0f, 1.0f };
			const float ys[4] = {  1.0f, 1.0f, -1.0f, -1.0f };
			for (int i = 0; i < 4; ++i)
			{
				quad[i].position[0] = xs[i];
				quad[i].position[1] = ys[i];
				quad[i].position[2] = clear.depth;
				quad[i].position[3] = 1.0f;
				quad[i].color[0] = clear.color[0];
				quad[i].color[1] = clear.color[1];
				quad[i].color[2] = clear.color[2];
				quad[i].color[3] = clear.color[3];
				quad[i].fog = 1.0f;
			}

			// Temporarily cover the full target with viewport so quad fills any scissor rect cleanly
			[m_impl->currentEncoder setViewport:MTLViewport{
				0.0, 0.0, static_cast<double>(pixW), static_cast<double>(pixH), 0.0, 1.0
			}];

			// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Fall back to full combiner if specialized clear pipeline creation fails.
			const uint8_t clearVariant = m_impl->selectCombinerVariant(clearBind, true);
			if (!m_impl->bindPipelineForDraw(false, clearPipe, RHI::kInvalidVertexShader, RHI::kInvalidPixelShader, nullptr, 0u, clearVariant) &&
				(clearVariant == RHI::kGfxCombinerVariant_Full ||
				 !m_impl->bindPipelineForDraw(false, clearPipe, RHI::kInvalidVertexShader, RHI::kInvalidPixelShader, nullptr, 0u, RHI::kGfxCombinerVariant_Full)))
			{
				[m_impl->currentEncoder setScissorRect:MTLScissorRect{ 0u, 0u, pixW, pixH }];
				m_impl->applyViewportScaled(viewport);
				return false;
			}
			m_impl->applyCommonDrawState(clearPipe, clearBind, true /* forceGammaDisable */);
			FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
			size_t vOffset = 0u;
			if (m_impl->ensureCanonicalCapacity(ring, sizeof(quad), 16u, vOffset))
			{
				std::memcpy(static_cast<uint8_t *>([ring.canonicalBuffer contents]) + vOffset, quad.data(), sizeof(quad));
				[m_impl->currentEncoder setVertexBuffer:ring.canonicalBuffer offset:vOffset atIndex:0];
				m_impl->boundVertexBuffer = ring.canonicalBuffer;
				m_impl->boundVertexOffset = static_cast<uint32_t>(vOffset);

				if (isPartialRectClear)
				{
					const uint32_t rectNum = (std::min)(clear.rectCount, static_cast<uint32_t>(clear.rects.size()));
					for (uint32_t i = 0u; i < rectNum; ++i)
					{
						const RHI::GfxRect &r = clear.rects[i];
						const NSUInteger x0 = static_cast<NSUInteger>(std::clamp(static_cast<uint32_t>(r.left * sx), 0u, pixW));
						const NSUInteger y0 = static_cast<NSUInteger>(std::clamp(static_cast<uint32_t>(r.top * sy), 0u, pixH));
						const NSUInteger x1 = static_cast<NSUInteger>(std::clamp(static_cast<uint32_t>(r.right * sx), 0u, pixW));
						const NSUInteger y1 = static_cast<NSUInteger>(std::clamp(static_cast<uint32_t>(r.bottom * sy), 0u, pixH));
						if (x1 <= x0 || y1 <= y0)
						{
							continue;
						}
						[m_impl->currentEncoder setScissorRect:MTLScissorRect{ x0, y0, x1 - x0, y1 - y0 }];
						[m_impl->currentEncoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
					}
				}
				else
				{
					const NSUInteger x0 = static_cast<NSUInteger>(std::clamp(static_cast<uint32_t>(viewport.x * sx), 0u, pixW));
					const NSUInteger y0 = static_cast<NSUInteger>(std::clamp(static_cast<uint32_t>(viewport.y * sy), 0u, pixH));
					const NSUInteger x1 = static_cast<NSUInteger>(std::clamp(static_cast<uint32_t>((viewport.x + viewport.width) * sx), 0u, pixW));
					const NSUInteger y1 = static_cast<NSUInteger>(std::clamp(static_cast<uint32_t>((viewport.y + viewport.height) * sy), 0u, pixH));
					if (x1 > x0 && y1 > y0)
					{
						[m_impl->currentEncoder setScissorRect:MTLScissorRect{ x0, y0, x1 - x0, y1 - y0 }];
						[m_impl->currentEncoder drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
					}
				}
			}

			// Restore full-target scissor and logical viewport
			[m_impl->currentEncoder setScissorRect:MTLScissorRect{ 0u, 0u, pixW, pixH }];
			m_impl->applyViewportScaled(viewport);
		}

		return true;
	}
}

void MetalBackend::endPass()
{
	@autoreleasepool
	{
		m_impl->endActiveEncoder();
		m_impl->pendingReopenTarget = false;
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
	// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Drain ARC autoreleased MTLBuffer retainers from -[MTLBuffer contents] (issue #543).
	@autoreleasepool
	{
		if (!m_impl->deviceReady || !vertices || !vertexCount)
		{
			return false;
		}
		if (m_impl->pendingReopenTarget && !m_impl->currentEncoder)
		{
			if (!beginPass(m_impl->savedTarget, m_impl->savedViewport, RHI::GfxClearParams{}))
			{
				return false;
			}
		}
		if (!m_impl->currentEncoder)
		{
			return false;
		}

		if (!m_impl->bindPipelineForDraw(false, pipeline, RHI::kInvalidVertexShader, bindings.pixelShader, nullptr, 0u, m_impl->selectCombinerVariant(bindings)))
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
}

bool MetalBackend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw)
{
	// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Drain ARC autoreleased MTLBuffer retainers from -[MTLBuffer contents] (issue #543).
	@autoreleasepool
	{
		if (!m_impl->deviceReady || draw.vertexBuffer == RHI::kInvalidBuffer)
		{
			return false;
		}
		if (m_impl->pendingReopenTarget && !m_impl->currentEncoder)
		{
			if (!beginPass(m_impl->savedTarget, m_impl->savedViewport, RHI::GfxClearParams{}))
			{
				return false;
			}
		}
		if (!m_impl->currentEncoder)
		{
			return false;
		}

		MTLBufferResource *vbRes = m_impl->findBuffer(draw.vertexBuffer);
		if (!vbRes || !vbRes->buffer)
		{
			return false;
		}

		const bool indexed = (draw.indexBuffer != RHI::kInvalidBuffer && draw.indexCount > 0u);
		id<MTLBuffer> indexBuffer = nil;
		if (indexed)
		{
			MTLBufferResource *ibRes = m_impl->findBuffer(draw.indexBuffer);
			if (!ibRes || !ibRes->buffer)
			{
				return false;
			}
			indexBuffer = ibRes->buffer;
			if (ibRes->activePoolIndex < ibRes->pool.size())
			{
				ibRes->pool[ibRes->activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
			}
		}

		const bool usingCustomVs = (draw.vertexShader != RHI::kInvalidVertexShader &&
			m_impl->vertexShaders.find(draw.vertexShader) != m_impl->vertexShaders.end());

		if (!draw.vertexUniforms)
		{
			return false;
		}
		const bool instanced = (!usingCustomVs &&
			draw.instanceData != nullptr &&
			draw.instanceCount > 1u &&
			m_impl->ffpInstancedVS != nil);

		if (!m_impl->bindPipelineForDraw(
			true,
			draw.pipeline,
			usingCustomVs ? draw.vertexShader : RHI::kInvalidVertexShader,
			draw.bindings.pixelShader,
			&draw.vertexLayout,
			instanced ? 1u : 0u,
			m_impl->selectCombinerVariant(draw.bindings)))
		{
			return false;
		}

		m_impl->applyCommonDrawState(draw.pipeline, draw.bindings);

		const float pixW = (m_impl->activeTarget.colorTexture != RHI::kInvalidTexture)
			? static_cast<float>(m_impl->targetWidth)
			: static_cast<float>(m_impl->drawablePixW ? m_impl->drawablePixW : m_impl->targetWidth);
		const float pixH = (m_impl->activeTarget.colorTexture != RHI::kInvalidTexture)
			? static_cast<float>(m_impl->targetHeight)
			: static_cast<float>(m_impl->drawablePixH ? m_impl->drawablePixH : m_impl->targetHeight);

		if (usingCustomVs)
		{
			MetalVsCustomConstantsBlock vsCustom;
			if (draw.vertexShaderConstants)
			{
				for (size_t i = 0u; i < 96u; ++i)
				{
					for (size_t c = 0u; c < 4u; ++c)
					{
						vsCustom.constants[i][c] = (*draw.vertexShaderConstants)[i][c];
					}
				}
			}
			std::memcpy(vsCustom.viewport, draw.vertexUniforms->viewport, sizeof(vsCustom.viewport));
			vsCustom.flags[0] = draw.vertexUniforms->fogEnable;
			vsCustom.physicalViewport[0] = pixW;
			vsCustom.physicalViewport[1] = pixH;

			// GeneralsX @performance Mr. Meeseeks 24/12/2026 Skip custom VS constant ring upload and bind when unchanged.
			if (!m_impl->hasLastVsCustomBlock ||
				std::memcmp(&vsCustom, &m_impl->lastVsCustomBlock, sizeof(vsCustom)) != 0)
			{
				FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
				id<MTLBuffer> targetBuf = nil;
				size_t uboOffset = 0u;
				if (m_impl->ensureUniformCapacity(ring, sizeof(MetalVsCustomConstantsBlock), targetBuf, uboOffset))
				{
					std::memcpy(static_cast<uint8_t *>([targetBuf contents]) + uboOffset,
						&vsCustom, sizeof(MetalVsCustomConstantsBlock));
					[m_impl->currentEncoder setVertexBuffer:targetBuf offset:uboOffset atIndex:2];
					m_impl->lastVsCustomBlock = vsCustom;
					m_impl->hasLastVsCustomBlock = true;
					m_impl->hasLastVertexBlock = false;
				}
			}
		}
		else
		{
			const uint32_t fvfFlags = fvfFlagsFromLayout(draw.vertexLayout);
			const bool versionSkip = (m_impl->hasLastVertexBlock &&
				draw.vertexUniforms->version != 0u &&
				draw.vertexUniforms->version == m_impl->lastVertexUniformVersion &&
				fvfFlags == m_impl->lastVertexFvfFlags &&
				pixW == m_impl->lastVertexPixW &&
				pixH == m_impl->lastVertexPixH);
			if (!versionSkip)
			{
				// GeneralsX @performance Mr. Meeseeks 24/12/2026 Direct-pack vertex uniforms into ring buffer (no stack copy or 2 KB memcmp).
				FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
				id<MTLBuffer> targetBuf = nil;
				size_t uboOffset = 0u;
				if (!m_impl->ensureUniformCapacity(ring, sizeof(MetalVertexUniformBlock), targetBuf, uboOffset))
				{
					return false;
				}
				auto *dstBlock = reinterpret_cast<MetalVertexUniformBlock *>(
					static_cast<uint8_t *>([targetBuf contents]) + uboOffset);
				packMetalVertexUniformBlockInto(*dstBlock, *draw.vertexUniforms, fvfFlags, pixW, pixH);
				[m_impl->currentEncoder setVertexBuffer:targetBuf offset:uboOffset atIndex:2];
				m_impl->hasLastVertexBlock = true;
				m_impl->hasLastVsCustomBlock = false;
				m_impl->lastVertexUniformVersion = draw.vertexUniforms->version;
				m_impl->lastVertexFvfFlags = fvfFlags;
				m_impl->lastVertexPixW = pixW;
				m_impl->lastVertexPixH = pixH;
			}

			if (!m_impl->defaultAttrBound)
			{
				[m_impl->currentEncoder setVertexBuffer:m_impl->defaultAttrBuffer offset:0 atIndex:1];
				m_impl->defaultAttrBound = true;
			}
		}

		if (vbRes->activePoolIndex < vbRes->pool.size())
		{
			vbRes->pool[vbRes->activePoolIndex].lastUsedFrame = m_impl->currentFrameId;
		}
		id<MTLBuffer> vb = vbRes->buffer;
		if (m_impl->boundVertexBuffer != vb || m_impl->boundVertexOffset != draw.vertexOffsetBytes)
		{
			[m_impl->currentEncoder setVertexBuffer:vb offset:draw.vertexOffsetBytes atIndex:0];
			m_impl->boundVertexBuffer = vb;
			m_impl->boundVertexOffset = draw.vertexOffsetBytes;
		}

		if (instanced)
		{
			FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
			const size_t instBytes = static_cast<size_t>(draw.instanceCount) * sizeof(RHI::GfxRigidInstanceData);
			id<MTLBuffer> instBuf = nil;
			size_t instOffset = 0u;
			if (!m_impl->ensureUniformCapacity(ring, instBytes, instBuf, instOffset))
			{
				return false;
			}
			std::memcpy(static_cast<uint8_t *>([instBuf contents]) + instOffset, draw.instanceData, instBytes);
			[m_impl->currentEncoder setVertexBuffer:instBuf offset:instOffset atIndex:3];
		}

		const uint32_t instanceCount = instanced ? draw.instanceCount : 1u;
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
				instanceCount:instanceCount
				baseVertex:static_cast<NSInteger>(draw.baseVertex)
				baseInstance:0];
		}
		else
		{
			[m_impl->currentEncoder drawPrimitives:prim vertexStart:0 vertexCount:draw.vertexCount instanceCount:instanceCount baseInstance:0];
		}

		return true;
	}
}

bool MetalBackend::drawGpuBillboards(const RHI::GfxBillboardDrawDesc &draw)
{
	// GeneralsX @bugfix Mr. Meeseeks 27/12/2026 Drain ARC autoreleased MTLBuffer retainers from -[MTLBuffer contents] (issue #543).
	@autoreleasepool
	{
		if (!m_impl->deviceReady || !m_impl->ffpBillboardVS ||
			!draw.instances || draw.instanceCount == 0u || !draw.vertexUniforms)
		{
			return false;
		}
		// GeneralsX @bugfix Mr. Meeseeks 26/12/2026 Reopen render pass if a dirty texture upload closed the encoder.
		if (m_impl->pendingReopenTarget && !m_impl->currentEncoder)
		{
			if (!beginPass(m_impl->savedTarget, m_impl->savedViewport, RHI::GfxClearParams{}))
			{
				return false;
			}
		}
		if (!m_impl->currentEncoder)
		{
			return false;
		}

		if (!m_impl->bindPipelineForDraw(
			true,
			draw.pipeline,
			RHI::kInvalidVertexShader,
			draw.bindings.pixelShader,
			nullptr,
			2u,
			m_impl->selectCombinerVariant(draw.bindings)))
		{
			return false;
		}

		m_impl->applyCommonDrawState(draw.pipeline, draw.bindings);

		const float pixW = (m_impl->activeTarget.colorTexture != RHI::kInvalidTexture)
			? static_cast<float>(m_impl->targetWidth)
			: static_cast<float>(m_impl->drawablePixW ? m_impl->drawablePixW : m_impl->targetWidth);
		const float pixH = (m_impl->activeTarget.colorTexture != RHI::kInvalidTexture)
			? static_cast<float>(m_impl->targetHeight)
			: static_cast<float>(m_impl->drawablePixH ? m_impl->drawablePixH : m_impl->targetHeight);

		constexpr uint32_t kBillboardFvfFlags = 4u; // hasDiffuse
		const bool versionSkip = (m_impl->hasLastVertexBlock &&
			draw.vertexUniforms->version != 0u &&
			draw.vertexUniforms->version == m_impl->lastVertexUniformVersion &&
			kBillboardFvfFlags == m_impl->lastVertexFvfFlags &&
			pixW == m_impl->lastVertexPixW &&
			pixH == m_impl->lastVertexPixH);
		if (!versionSkip)
		{
			FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
			id<MTLBuffer> targetBuf = nil;
			size_t uboOffset = 0u;
			if (!m_impl->ensureUniformCapacity(ring, sizeof(MetalVertexUniformBlock), targetBuf, uboOffset))
			{
				return false;
			}
			auto *dstBlock = reinterpret_cast<MetalVertexUniformBlock *>(
				static_cast<uint8_t *>([targetBuf contents]) + uboOffset);
			packMetalVertexUniformBlockInto(*dstBlock, *draw.vertexUniforms, kBillboardFvfFlags, pixW, pixH);
			[m_impl->currentEncoder setVertexBuffer:targetBuf offset:uboOffset atIndex:2];
			m_impl->hasLastVertexBlock = true;
			m_impl->hasLastVsCustomBlock = false;
			m_impl->lastVertexUniformVersion = draw.vertexUniforms->version;
			m_impl->lastVertexFvfFlags = kBillboardFvfFlags;
			m_impl->lastVertexPixW = pixW;
			m_impl->lastVertexPixH = pixH;
		}

		FrameRingResources &ring = m_impl->frameRings[m_impl->frameIndex];
		const size_t instBytes = static_cast<size_t>(draw.instanceCount) * sizeof(RHI::GfxBillboardInstanceData);
		id<MTLBuffer> instBuf = nil;
		size_t instOffset = 0u;
		if (!m_impl->ensureUniformCapacity(ring, instBytes, instBuf, instOffset))
		{
			return false;
		}
		std::memcpy(static_cast<uint8_t *>([instBuf contents]) + instOffset, draw.instances, instBytes);
		[m_impl->currentEncoder setVertexBuffer:instBuf offset:instOffset atIndex:3];

		[m_impl->currentEncoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:draw.instanceCount baseInstance:0];
		return true;
	}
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
		m_impl->pendingReopenTarget = false;
		if (m_impl->currentCommandBuffer)
		{
			if (m_impl->currentDrawable)
			{
				[m_impl->currentCommandBuffer presentDrawable:m_impl->currentDrawable];
			}
			std::shared_ptr<std::atomic<uint64_t>> completedPtr = m_impl->completedFrameId;
			std::shared_ptr<std::atomic<uint64_t>> gpuTimePtr = m_impl->lastGpuFrameTimeNs;
			std::shared_ptr<std::atomic<uint64_t>> gpuSeqPtr = m_impl->lastGpuFrameSeq;
			const uint64_t submittedFrame = m_impl->currentFrameId;
			__block dispatch_semaphore_t sem = m_impl->inFlightSemaphore;
			[m_impl->currentCommandBuffer addCompletedHandler:^(id<MTLCommandBuffer> completedBuffer) {
				if (gpuTimePtr && completedBuffer)
				{
					const double startSec = completedBuffer.GPUStartTime;
					const double endSec = completedBuffer.GPUEndTime;
					if (startSec > 0.0 && endSec > startSec)
					{
						const double deltaNs = (endSec - startSec) * 1.0e9;
						if (deltaNs > 0.0 && deltaNs < 1.0e10)
						{
							gpuTimePtr->store(static_cast<uint64_t>(deltaNs), std::memory_order_release);
							if (gpuSeqPtr)
							{
								gpuSeqPtr->fetch_add(1u, std::memory_order_release);
							}
						}
					}
				}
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

uint64_t MetalBackend::queryLastGpuFrameTimeNs() const
{
	return (m_impl && m_impl->lastGpuFrameTimeNs)
		? m_impl->lastGpuFrameTimeNs->load(std::memory_order_acquire)
		: 0u;
}

uint64_t MetalBackend::queryLastGpuFrameSample(uint64_t *outSeq) const
{
	if (!m_impl || !m_impl->lastGpuFrameSeq || !m_impl->lastGpuFrameTimeNs)
	{
		if (outSeq) *outSeq = 0u;
		return 0u;
	}
	const uint64_t seq = m_impl->lastGpuFrameSeq->load(std::memory_order_acquire);
	if (outSeq) *outSeq = seq;
	return m_impl->lastGpuFrameTimeNs->load(std::memory_order_acquire);
}

} // namespace Metal
} // namespace Graphics
} // namespace GeneralsX
