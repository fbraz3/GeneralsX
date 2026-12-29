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

using BufferHandle = uint64_t;
constexpr BufferHandle kInvalidBuffer = 0u;

enum class GfxBufferType : uint32_t
{
	Vertex = 0,
	Index  = 1
};

enum class GfxBufferUsage : uint32_t
{
	Static  = 0,
	Dynamic = 1
};

enum class GfxBufferUpdateMode : uint32_t
{
	Default     = 0,
	Discard     = 1,
	NoOverwrite = 2
};

enum class GfxIndexFormat : uint32_t
{
	UInt16 = 0,
	UInt32 = 1
};

struct GfxBufferDesc
{
	GfxBufferType type   = GfxBufferType::Vertex;
	GfxBufferUsage usage = GfxBufferUsage::Static;
	uint32_t sizeBytes   = 0u;
};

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
	PointList     = 0,
	LineList      = 1,
	TriangleList  = 2,
	LineStrip     = 3,
	TriangleStrip = 4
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
	Clamp  = 3,
	Border = 4
};

enum class GfxFillMode : uint32_t
{
	Solid     = 0,
	Wireframe = 1,
	Point     = 2
};

enum class GfxBlendOp : uint32_t
{
	Add         = 0,
	Subtract    = 1,
	RevSubtract = 2,
	Min         = 3,
	Max         = 4
};

struct GfxRect
{
	uint32_t left   = 0u;
	uint32_t top    = 0u;
	uint32_t right  = 0u;
	uint32_t bottom = 0u;
};

using PixelShaderHandle = uint32_t;
constexpr PixelShaderHandle kInvalidPixelShader = 0u;

using VertexShaderHandle = uint32_t;
constexpr VertexShaderHandle kInvalidVertexShader = 0u;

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
	uint32_t specularEnable;
	uint32_t shaderPadding1;
};

static_assert(sizeof(GfxCombinerUniforms) == 160);

struct GfxPipelineState
{
	GfxPrimitiveTopology topology = GfxPrimitiveTopology::TriangleList;
	bool alphaBlendEnable         = false;
	GfxBlendFactor srcBlend       = GfxBlendFactor::One;
	GfxBlendFactor dstBlend       = GfxBlendFactor::Zero;
	GfxBlendOp blendOp            = GfxBlendOp::Add;
	uint32_t colorWriteMask       = GfxColorWrite_All;
	bool depthTestEnable          = true;
	bool depthWriteEnable         = true;
	GfxCompareFunc depthFunc      = GfxCompareFunc::LessEqual;
	GfxCullMode cullMode          = GfxCullMode::Back;
	GfxFillMode fillMode          = GfxFillMode::Solid;
	int32_t zBias                 = 0;
	uint32_t clipPlaneMask        = 0u;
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
	float mipLodBias          = 0.0f;
	uint32_t borderColor      = 0u;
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
	bool supportsBCCompression     = false;
	bool supportsMSAA4x            = true;
	bool supportsGpuFixedFunction  = false;
	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.1 hardware rigid mesh instancing capability
	bool supportsGpuInstancing     = false;
	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 GPU billboard particle instancing capability
	bool supportsGpuBillboardInstancing = false;
	bool supportsZBias             = false;
	bool supportsBlendOp           = false;
	bool supportsBorderAddress     = false;
	bool supportsGammaRamp         = false;
	bool supportsDot3              = false;
	bool supportsSpecular          = false;
	bool supportsBgraTextures      = false;
	bool supportsBumpEnvMap        = false;
	std::vector<GfxDisplayMode> displayModes;
	GfxDisplayMode defaultDisplayMode;
};

struct GfxSwapchainDesc
{
	void *nativeWindow       = nullptr;
	uint32_t width           = 1024u;
	uint32_t height          = 768u;
	uint32_t sampleCount     = 1u;
	bool windowed            = true;
	uint32_t presentInterval = 0u;
};

struct GfxDrawBindings
{
	std::array<TextureHandle, 4> textures = { kInvalidTexture, kInvalidTexture, kInvalidTexture, kInvalidTexture };
	std::array<GfxSamplerState, 4> samplers = {};
	GfxCombinerUniforms uniforms = {};
	PixelShaderHandle pixelShader = kInvalidPixelShader;
	std::array<std::array<float, 4>, 8> pixelShaderConstants = {};
	std::array<uint32_t, 4> colorArg0 = { 1u, 1u, 1u, 1u };
	std::array<uint32_t, 4> alphaArg0 = { 1u, 1u, 1u, 1u };
	std::array<uint32_t, 4> texTransformFlags = {};
	std::array<std::array<float, 4>, 4> bumpEnvMat = {};
	std::array<std::array<float, 2>, 4> bumpEnvLum = {};
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Version counter for combiner/PS-visible state caching in backends.
	uint32_t combinerVersion = 0u;
};

// GeneralsX @performance Mr. Meeseeks 27/12/2026 Specialized combiner fragment shader variants to preserve Early-Z/HSR and cut fillrate.
enum GfxCombinerVariant : uint8_t
{
	kGfxCombinerVariant_Full        = 0u, // Full combiner + alpha-test discard
	kGfxCombinerVariant_NoDiscard   = 1u, // Full combiner, no discard
	kGfxCombinerVariant_FastTex0Mod = 2u, // Single tex0 * diffuse + fog, no discard
	kGfxCombinerVariant_FastDiffuse = 3u  // Diffuse + fog only, 0 texture fetches, no discard
};

inline uint8_t selectCombinerVariant(
	const GfxDrawBindings &bindings,
	bool useGamma = false,
	bool checkBorderSampler = false)
{
	if (bindings.pixelShader != kInvalidPixelShader)
	{
		return kGfxCombinerVariant_Full;
	}
	const GfxCombinerUniforms &u = bindings.uniforms;
	if (u.alphaTestEnable != 0u)
	{
		return kGfxCombinerVariant_Full;
	}
	if (!useGamma && u.pixelShaderMode == 0u && u.specularEnable == 0u && u.colorOp1 == 1u)
	{
		auto isDiffuseOrCurrent = [](uint32_t a) { return a == 0u || a == 1u; };
		auto isTexModDiffuse = [&isDiffuseOrCurrent](uint32_t op, uint32_t a1, uint32_t a2) {
			return op == 4u && ((a1 == 2u && isDiffuseOrCurrent(a2)) || (isDiffuseOrCurrent(a1) && a2 == 2u));
		};
		auto isDiffuseOnly = [&isDiffuseOrCurrent](uint32_t op, uint32_t a1, uint32_t a2) {
			return op == 1u || (op == 2u && isDiffuseOrCurrent(a1)) || (op == 3u && isDiffuseOrCurrent(a2));
		};
		if (isDiffuseOnly(u.colorOp0, u.colorArg10, u.colorArg20) &&
			isDiffuseOnly(u.alphaOp0, u.alphaArg10, u.alphaArg20))
		{
			return kGfxCombinerVariant_FastDiffuse;
		}
		const bool noProjOrBorder0 = ((bindings.texTransformFlags[0] & 0x100u) == 0u) &&
			(!checkBorderSampler ||
				(bindings.samplers[0].addressU != GfxAddressMode::Border &&
				 bindings.samplers[0].addressV != GfxAddressMode::Border));
		if (noProjOrBorder0 &&
			isTexModDiffuse(u.colorOp0, u.colorArg10, u.colorArg20) &&
			isTexModDiffuse(u.alphaOp0, u.alphaArg10, u.alphaArg20))
		{
			return kGfxCombinerVariant_FastTex0Mod;
		}
	}
	return kGfxCombinerVariant_NoDiscard;
}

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
	uint32_t rectCount = 0u;
	std::array<GfxRect, 8> rects = {};
};

enum class GfxVertexAttrSemantic : uint32_t
{
	Position    = 0,
	PositionRHW = 1,
	Normal      = 2,
	Diffuse     = 3,
	Specular    = 4,
	TexCoord0   = 5,
	TexCoord1   = 6,
	TexCoord2   = 7,
	TexCoord3   = 8
};

enum class GfxVertexAttrFormat : uint32_t
{
	Float1     = 0,
	Float2     = 1,
	Float3     = 2,
	Float4     = 3,
	ColorBGRA8 = 4
};

struct GfxVertexAttribute
{
	GfxVertexAttrSemantic semantic = GfxVertexAttrSemantic::Position;
	GfxVertexAttrFormat format     = GfxVertexAttrFormat::Float3;
	uint32_t offset                = 0u;
};

struct GfxVertexLayout
{
	uint32_t fvfKey         = 0u;
	uint32_t stride         = 0u;
	bool preTransformed     = false;
	uint32_t attributeCount = 0u;
	std::array<GfxVertexAttribute, 9> attributes = {};
};

struct GfxLightData
{
	uint32_t type          = 0u;
	uint32_t enabled       = 0u;
	float range            = 0.0f;
	float falloff          = 1.0f;
	float position[4]      = {};
	float direction[4]     = {};
	float diffuse[4]       = {};
	float ambient[4]       = {};
	float specular[4]      = {};
	float attenuation[4]   = { 1.0f, 0.0f, 0.0f, 0.0f };
	float spotAngles[4]    = {}; // cos(theta/2), cos(phi/2), theta, phi
};

struct GfxVertexUniforms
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
	float viewport[4]            = {}; // x, y, width, height
	float materialDiffuse[4]     = { 1.0f, 1.0f, 1.0f, 1.0f };
	float materialAmbient[4]     = { 1.0f, 1.0f, 1.0f, 1.0f };
	float materialSpecular[4]    = {};
	float materialEmissive[4]    = {};
	float globalAmbient[4]       = {};
	float materialPower          = 0.0f;
	uint32_t lightingEnable      = 0u;
	uint32_t colorVertex         = 1u;
	uint32_t normalizeNormals    = 0u;
	uint32_t specularEnable      = 0u;
	uint32_t diffuseSource       = 0u;
	uint32_t ambientSource       = 0u;
	uint32_t emissiveSource      = 0u;
	uint32_t specularSource      = 0u;
	uint32_t fogEnable           = 0u;
	uint32_t fogVertexMode       = 0u;
	uint32_t rangeFogEnable      = 0u;
	float fogStart               = 0.0f;
	float fogEnd                 = 1.0f;
	float fogDensity             = 1.0f;
	uint32_t localViewer         = 1u;
	uint32_t clipPlaneMask       = 0u;
	uint32_t version             = 0u;
	float clipPlanes[6][4]       = {};
	std::array<GfxLightData, 8> lights = {};
};

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.1 per-instance 3x4 affine worldView transform (row-major; premultiplied with active view matrix by D3D8Frontend for bit-exact D3DCMP_EQUAL depth parity with ffp_vs)
struct GfxRigidInstanceData
{
	float row0[4];
	float row1[4];
	float row2[4];
};

static_assert(sizeof(GfxRigidInstanceData) == 48);

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 per-instance camera-space billboard quad data
struct GfxBillboardInstanceData
{
	float center[3];   // Camera-space center (x, y, z)
	uint32_t color;    // Packed D3DCOLOR BGRA8 (0xAARRGGBB)
	float uvRect[4];   // (u0, v0, u1, v1) = (left, top, right, bottom)
	float axes[4];     // (rightX, rightY, upX, upY) half-size camera-plane axes
};

static_assert(sizeof(GfxBillboardInstanceData) == 48);

struct GfxBillboardDrawDesc
{
	GfxPipelineState pipeline;
	GfxDrawBindings bindings;
	const GfxVertexUniforms *vertexUniforms = nullptr;
	const GfxBillboardInstanceData *instances = nullptr;
	uint32_t instanceCount = 0u;
};

struct GfxGpuDrawDesc
{
	GfxPipelineState pipeline;
	GfxDrawBindings bindings;
	GfxVertexLayout vertexLayout;
	// GeneralsX @performance Mr. Meeseeks 24/12/2026 Pass vertex uniforms by pointer to avoid ~2 KB copy per draw
	const GfxVertexUniforms *vertexUniforms = nullptr;
	BufferHandle vertexBuffer     = kInvalidBuffer;
	uint32_t vertexOffsetBytes    = 0u;
	uint32_t vertexCount          = 0u;
	BufferHandle indexBuffer      = kInvalidBuffer;
	GfxIndexFormat indexFormat    = GfxIndexFormat::UInt16;
	uint32_t indexStart           = 0u;
	uint32_t indexCount           = 0u;
	int32_t baseVertex            = 0;
	VertexShaderHandle vertexShader = kInvalidVertexShader;
	const std::array<std::array<float, 4>, 96> *vertexShaderConstants = nullptr;
	const GfxRigidInstanceData *instanceData = nullptr;
	uint32_t instanceCount        = 1u;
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
	virtual bool isDeviceLost() const { return false; }

	virtual bool supportsCustomPixelShaders() const { return false; }
	virtual PixelShaderHandle createPixelShader(const uint32_t *, uint32_t) { return kInvalidPixelShader; }
	virtual void destroyPixelShader(PixelShaderHandle) {}

	virtual bool supportsCustomVertexShaders() const { return false; }
	virtual VertexShaderHandle createVertexShader(const uint32_t *, uint32_t, const uint32_t *, uint32_t) { return kInvalidVertexShader; }
	virtual void destroyVertexShader(VertexShaderHandle) {}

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
	virtual bool copyTexture(
		TextureHandle,
		uint32_t,
		const GfxRect *,
		TextureHandle,
		uint32_t,
		uint32_t,
		uint32_t) { return false; }
	virtual bool readbackTexture(
		TextureHandle,
		uint32_t,
		const GfxRect *,
		uint8_t *,
		uint32_t) { return false; }
	virtual void setGammaRamp(const uint16_t[256], const uint16_t[256], const uint16_t[256]) {}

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

	// Optional GPU-resident buffer & fixed-function T&L fast path (enabled when GfxAdapterInfo::supportsGpuFixedFunction is true).
	virtual BufferHandle createBuffer(const GfxBufferDesc &desc) { return kInvalidBuffer; }
	virtual void destroyBuffer(BufferHandle) {}
	virtual bool updateBuffer(BufferHandle, uint32_t, const void *, uint32_t, GfxBufferUpdateMode) { return false; }
	virtual void *mapBuffer(BufferHandle, uint32_t, uint32_t, GfxBufferUpdateMode) { return nullptr; }
	virtual void unmapBuffer(BufferHandle) {}
	virtual bool drawGpuBuffers(const GfxGpuDrawDesc &) { return false; }
	virtual bool drawGpuBillboards(const GfxBillboardDrawDesc &draw) { (void)draw; return false; }

	virtual bool present() = 0;

	// Optional asynchronous GPU frame duration in nanoseconds (0 when unsupported or not yet available).
	// GeneralsX @feature Mr. Meeseeks 29/12/2026 GPU timestamp telemetry for Dynamic Resolution Scaling
	virtual uint64_t queryLastGpuFrameTimeNs() const { return 0u; }
	// Returns duration in nanoseconds and writes a monotonic completion sequence id into *outSeq (if non-null).
	virtual uint64_t queryLastGpuFrameSample(uint64_t *outSeq) const
	{
		if (outSeq)
		{
			*outSeq = 0u;
		}
		return queryLastGpuFrameTimeNs();
	}
};

} // namespace RHI
} // namespace Graphics
} // namespace GeneralsX
