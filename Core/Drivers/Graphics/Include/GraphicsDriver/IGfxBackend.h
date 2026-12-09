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
//  IGfxBackend.h
//  Backend-agnostic internal RHI contract consumed by D3D8Frontend
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Separate D3D8 COM frontend from GPU backends
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace RHI
{

using TextureHandle = uint64_t;
constexpr TextureHandle kInvalidTexture = 0u;

enum class GfxPixelFormat : uint32_t
{
	Unknown = 0,
	RGBA8Unorm,
	BGRA8Unorm,
	BC1RGBAUnorm,
	BC2RGBAUnorm,
	BC3RGBAUnorm,
	Depth24Stencil8
};

enum GfxTextureUsageBits : uint32_t
{
	GfxTextureUsage_Sampled      = 1u << 0,
	GfxTextureUsage_RenderTarget = 1u << 1,
	GfxTextureUsage_DepthStencil = 1u << 2
};

enum class GfxPrimitiveTopology : uint32_t
{
	PointList    = 0,
	LineList     = 1,
	TriangleList = 2
};

enum class GfxCullMode : uint32_t
{
	None  = 0,
	Front = 1,
	Back  = 2
};

enum class GfxCompareFunc : uint32_t
{
	Never        = 1,
	Less         = 2,
	Equal        = 3,
	LessEqual    = 4,
	Greater      = 5,
	NotEqual     = 6,
	GreaterEqual = 7,
	Always       = 8
};

enum class GfxBlendFactor : uint32_t
{
	Zero         = 1,
	One          = 2,
	SrcColor     = 3,
	InvSrcColor  = 4,
	SrcAlpha     = 5,
	InvSrcAlpha  = 6,
	DstAlpha     = 7,
	InvDstAlpha  = 8,
	DstColor     = 9,
	InvDstColor  = 10
};

enum class GfxStencilOp : uint32_t
{
	Keep     = 1,
	Zero     = 2,
	Replace  = 3,
	IncrSat  = 4,
	DecrSat  = 5,
	Invert   = 6,
	IncrWrap = 7,
	DecrWrap = 8
};

enum class GfxAddressMode : uint32_t
{
	Wrap   = 1,
	Mirror = 2,
	Clamp  = 3
};

enum class GfxFilterMode : uint32_t
{
	Nearest = 0,
	Linear  = 1
};

enum GfxClearFlagBits : uint32_t
{
	GfxClear_None    = 0u,
	GfxClear_Color   = 1u << 0,
	GfxClear_Depth   = 1u << 1,
	GfxClear_Stencil = 1u << 2
};

enum GfxColorWriteBits : uint32_t
{
	GfxColorWrite_Red   = 1u << 0,
	GfxColorWrite_Green = 1u << 1,
	GfxColorWrite_Blue  = 1u << 2,
	GfxColorWrite_Alpha = 1u << 3,
	GfxColorWrite_All   = GfxColorWrite_Red | GfxColorWrite_Green | GfxColorWrite_Blue | GfxColorWrite_Alpha
};

struct GfxCanonicalVertex
{
	float position[4];
	float color[4];
	float uv[4][2];
	float fog;
};

static_assert(sizeof(GfxCanonicalVertex) == 68);

struct GfxCombinerUniforms
{
	uint32_t colorOp0;
	uint32_t colorArg10;
	uint32_t colorArg20;
	uint32_t alphaOp0;
	uint32_t alphaArg10;
	uint32_t alphaArg20;
	uint32_t colorOp1;
	uint32_t colorArg11;
	uint32_t colorArg21;
	uint32_t alphaOp1;
	uint32_t alphaArg11;
	uint32_t alphaArg21;
	uint32_t colorOp2;
	uint32_t colorArg12;
	uint32_t colorArg22;
	uint32_t alphaOp2;
	uint32_t alphaArg12;
	uint32_t alphaArg22;
	uint32_t colorOp3;
	uint32_t colorArg13;
	uint32_t colorArg23;
	uint32_t alphaOp3;
	uint32_t alphaArg13;
	uint32_t alphaArg23;
	float textureFactor[4];
	float fogColor[4];
	float alphaRef;
	uint32_t alphaFunc;
	uint32_t alphaTestEnable;
	uint32_t padding;
	uint32_t pixelShaderMode;
	uint32_t pixelShaderTextureCount;
	uint32_t shaderPadding0;
	uint32_t shaderPadding1;
};

static_assert(sizeof(GfxCombinerUniforms) == 160);

struct GfxPipelineState
{
	GfxPrimitiveTopology topology = GfxPrimitiveTopology::TriangleList;
	bool alphaBlendEnable         = false;
	GfxBlendFactor srcBlend       = GfxBlendFactor::One;
	GfxBlendFactor dstBlend       = GfxBlendFactor::Zero;
	uint32_t colorWriteMask       = GfxColorWrite_All;
	bool depthTestEnable          = true;
	bool depthWriteEnable         = true;
	GfxCompareFunc depthFunc      = GfxCompareFunc::LessEqual;
	GfxCullMode cullMode          = GfxCullMode::Back;
	bool stencilEnable            = false;
	GfxCompareFunc stencilFunc    = GfxCompareFunc::Always;
	GfxStencilOp stencilFail      = GfxStencilOp::Keep;
	GfxStencilOp stencilDepthFail = GfxStencilOp::Keep;
	GfxStencilOp stencilPass      = GfxStencilOp::Keep;
	uint32_t stencilReadMask      = 0xffu;
	uint32_t stencilWriteMask     = 0xffu;
	uint32_t stencilRef           = 0u;
};

struct GfxSamplerState
{
	GfxAddressMode addressU   = GfxAddressMode::Wrap;
	GfxAddressMode addressV   = GfxAddressMode::Wrap;
	GfxFilterMode magFilter   = GfxFilterMode::Nearest;
	GfxFilterMode minFilter   = GfxFilterMode::Nearest;
	GfxFilterMode mipFilter   = GfxFilterMode::Nearest;
	bool mipDisable           = true;
	bool anisotropic          = false;
	uint32_t maxMipLevel      = 0u;
	uint32_t maxAnisotropy    = 1u;
};

struct GfxViewport
{
	uint32_t x      = 0u;
	uint32_t y      = 0u;
	uint32_t width  = 0u;
	uint32_t height = 0u;
	float minZ      = 0.0f;
	float maxZ      = 1.0f;
};

struct GfxTextureDesc
{
	uint32_t width         = 1u;
	uint32_t height        = 1u;
	uint32_t mipLevels     = 1u;
	GfxPixelFormat format  = GfxPixelFormat::RGBA8Unorm;
	uint32_t usage         = GfxTextureUsage_Sampled;
};

struct GfxDisplayMode
{
	uint32_t width       = 1024u;
	uint32_t height      = 768u;
	uint32_t refreshRate = 60u;
};

struct GfxAdapterInfo
{
	std::string driverName;
	std::string description;
	uint32_t vendorId            = 0u;
	uint32_t deviceId            = 0u;
	uint32_t whqlLevel           = 1u;
	uint32_t maxTextureSize      = 8192u;
	uint32_t maxAnisotropy       = 16u;
	uint32_t availableTextureMem = 256u * 1024u * 1024u;
	bool supportsBCCompression   = false;
	bool supportsMSAA4x          = true;
	std::vector<GfxDisplayMode> displayModes;
	GfxDisplayMode defaultDisplayMode;
};

struct GfxSwapchainDesc
{
	void *nativeWindow   = nullptr;
	uint32_t width       = 1024u;
	uint32_t height      = 768u;
	uint32_t sampleCount = 1u;
	bool windowed        = true;
};

struct GfxDrawBindings
{
	std::array<TextureHandle, 4> textures = { kInvalidTexture, kInvalidTexture, kInvalidTexture, kInvalidTexture };
	std::array<GfxSamplerState, 4> samplers = {};
	GfxCombinerUniforms uniforms = {};
};

struct GfxRenderTargetBinding
{
	TextureHandle colorTexture = kInvalidTexture;
	uint32_t colorMipLevel     = 0u;
	TextureHandle depthTexture = kInvalidTexture;
	uint32_t depthMipLevel     = 0u;
	bool useDefaultDepth       = true;
};

struct GfxClearParams
{
	uint32_t flags = GfxClear_None;
	float color[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	float depth    = 1.0f;
	uint32_t stencil = 0u;
};

/**
 * Abstract low-level GPU execution interface driven by the shared D3D8Frontend.
 * Implementations are free of Direct3D 8 headers and manage native GPU resources.
 */
class IGfxBackend
{
public:
	virtual ~IGfxBackend() = default;

	virtual bool initializeAdapter() = 0;
	virtual GfxAdapterInfo queryAdapterInfo() const = 0;

	virtual bool createDevice(const GfxSwapchainDesc &desc) = 0;
	virtual void destroyDevice() = 0;
	virtual bool resetDevice(const GfxSwapchainDesc &desc) = 0;
	virtual bool canSubmitFrame() const { return true; }

	virtual TextureHandle createTexture(const GfxTextureDesc &desc) = 0;
	virtual void destroyTexture(TextureHandle handle) = 0;
	virtual bool uploadTextureMip(
		TextureHandle handle,
		uint32_t mipLevel,
		uint32_t width,
		uint32_t height,
		const uint8_t *data,
		uint32_t rowPitch,
		uint32_t rowCount) = 0;

	virtual bool beginPass(
		const GfxRenderTargetBinding &target,
		const GfxViewport &viewport,
		const GfxClearParams &clear) = 0;
	virtual void endPass() = 0;
	virtual void setViewport(const GfxViewport &viewport) = 0;

	virtual bool drawVertices(
		const GfxPipelineState &pipeline,
		const GfxDrawBindings &bindings,
		const GfxCanonicalVertex *vertices,
		uint32_t vertexCount,
		const uint32_t *indices,
		uint32_t indexCount) = 0;

	virtual bool present() = 0;
};

} // namespace RHI
} // namespace Graphics
} // namespace GeneralsX
