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
//  WebGLBackend.h
//  IGfxBackend implementation backed by Emscripten WebGL2 (OpenGL ES 3.0)
//  GeneralsX @feature Mr. Meeseeks 12/12/2026 WebGL2 browser backend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/IGfxBackend.h"
#include "WebGLShaders.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace WebGL
{

bool probeWebGL2Support(char *reasonBuffer, size_t reasonSize);

class WebGLBackend final : public RHI::IGfxBackend
{
public:
	explicit WebGLBackend(std::string *externalErrorSink = nullptr);
	~WebGLBackend() override;

	bool initializeAdapter() override;
	RHI::GfxAdapterInfo queryAdapterInfo() const override;

	bool createDevice(const RHI::GfxSwapchainDesc &desc) override;
	void destroyDevice() override;
	bool resetDevice(const RHI::GfxSwapchainDesc &desc) override;
	bool isDeviceLost() const override { return m_contextLost; }
	bool canSubmitFrame() const override;
	static bool canSubmitFrameActive();

	bool supportsCustomPixelShaders() const override { return true; }
	RHI::PixelShaderHandle createPixelShader(const uint32_t *bytecode, uint32_t dwordCount) override;
	void destroyPixelShader(RHI::PixelShaderHandle handle) override;

	bool supportsCustomVertexShaders() const override { return true; }
	RHI::VertexShaderHandle createVertexShader(
		const uint32_t *declaration,
		uint32_t declDwordCount,
		const uint32_t *function,
		uint32_t funcDwordCount) override;
	void destroyVertexShader(RHI::VertexShaderHandle handle) override;

	RHI::TextureHandle createTexture(const RHI::GfxTextureDesc &desc) override;
	void destroyTexture(RHI::TextureHandle handle) override;
	bool uploadTextureMip(
		RHI::TextureHandle handle,
		uint32_t mipLevel,
		uint32_t width,
		uint32_t height,
		const uint8_t *data,
		uint32_t rowPitch,
		uint32_t rowCount) override;
	bool copyTexture(
		RHI::TextureHandle src,
		uint32_t srcMip,
		const RHI::GfxRect *srcRect,
		RHI::TextureHandle dst,
		uint32_t dstMip,
		uint32_t dstX,
		uint32_t dstY) override;
	bool readbackTexture(
		RHI::TextureHandle src,
		uint32_t srcMip,
		const RHI::GfxRect *srcRect,
		uint8_t *outBuffer,
		uint32_t outRowPitch) override;
	void setGammaRamp(const uint16_t red[256], const uint16_t green[256], const uint16_t blue[256]) override;

	bool beginPass(
		const RHI::GfxRenderTargetBinding &target,
		const RHI::GfxViewport &viewport,
		const RHI::GfxClearParams &clear) override;
	void endPass() override;
	void setViewport(const RHI::GfxViewport &viewport) override;

	bool drawVertices(
		const RHI::GfxPipelineState &pipeline,
		const RHI::GfxDrawBindings &bindings,
		const RHI::GfxCanonicalVertex *vertices,
		uint32_t vertexCount,
		const uint32_t *indices,
		uint32_t indexCount) override;

	RHI::BufferHandle createBuffer(const RHI::GfxBufferDesc &desc) override;
	void destroyBuffer(RHI::BufferHandle handle) override;
	bool updateBuffer(
		RHI::BufferHandle handle,
		uint32_t offsetBytes,
		const void *data,
		uint32_t sizeBytes,
		RHI::GfxBufferUpdateMode mode) override;
	bool drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw) override;

	bool present() override;
	uint64_t queryLastGpuFrameTimeNs() const override;
	uint64_t queryLastGpuFrameSample(uint64_t *outSeq) const override;

	const std::string &lastError() const { return m_lastError; }
	void setContextLost(bool lost) { m_contextLost = lost; }

private:
	struct TextureResource
	{
		uint32_t glTexture = 0u;
		uint32_t width = 0u;
		uint32_t height = 0u;
		uint32_t mipLevels = 1u;
		RHI::GfxPixelFormat format = RHI::GfxPixelFormat::RGBA8Unorm;
		uint32_t usage = RHI::GfxTextureUsage_Sampled;
		uint32_t internalFormat = 0u;
		uint32_t glFormat = 0u;
		uint32_t glType = 0u;
		bool compressed = false;
	};

	struct BufferResource
	{
		uint32_t glBuffer = 0u;
		RHI::GfxBufferDesc desc;
		uint32_t allocatedBytes = 0u;
		bool usingScratch = false;
		uint32_t scratchGlBuffer = 0u;
		uint32_t scratchOffset = 0u;
	};

	struct ScratchPoolEntry
	{
		uint32_t glBuffer = 0u;
		size_t capacity = 0u;
	};

	struct TextureSlot
	{
		bool alive = false;
		TextureResource resource;
	};

	struct BufferSlot
	{
		bool alive = false;
		BufferResource resource;
	};

	struct CustomPixelShader
	{
		uint32_t fragShader = 0u;
	};

	struct CustomVertexShader
	{
		uint32_t vertShader = 0u;
		std::vector<WebGLVsInputElement> inputs;
	};

	struct ProgramCacheKey
	{
		RHI::VertexShaderHandle vertexShader = RHI::kInvalidVertexShader;
		RHI::PixelShaderHandle pixelShader = RHI::kInvalidPixelShader;
		bool isFfp = true;

		bool operator==(const ProgramCacheKey &other) const
		{
			return vertexShader == other.vertexShader &&
				pixelShader == other.pixelShader &&
				isFfp == other.isFfp;
		}
	};

	struct ProgramCacheKeyHash
	{
		size_t operator()(const ProgramCacheKey &key) const
		{
			uint64_t h = 14695981039346656037ull;
			auto mix = [&h](uint64_t v) {
				h ^= v;
				h *= 1099511628211ull;
			};
			mix(key.vertexShader);
			mix(key.pixelShader);
			mix(key.isFfp ? 1ull : 0ull);
			return static_cast<size_t>(h ^ (h >> 32));
		}
	};

	TextureResource *findTexture(RHI::TextureHandle handle);
	const TextureResource *findTexture(RHI::TextureHandle handle) const;
	BufferResource *findBuffer(RHI::BufferHandle handle);
	const BufferResource *findBuffer(RHI::BufferHandle handle) const;
	void setError(const std::string &err);
	void resetStateCache();
	void releaseSwapchainTargets();
	bool createSwapchainTargets(uint32_t width, uint32_t height, uint32_t sampleCount);
	uint32_t getOrCreateDepthRenderbuffer(uint32_t width, uint32_t height);
	uint32_t getOrCreateSampler(const RHI::GfxSamplerState &state);
	uint32_t getOrCreateProgram(RHI::VertexShaderHandle vsHandle, RHI::PixelShaderHandle psHandle, bool isFfp, int32_t &outFlipYLoc);
	void applyViewport(const RHI::GfxViewport &viewport, uint32_t targetHeight, bool flipY);
	void applyPipelineState(const RHI::GfxPipelineState &pipeline, bool flipWinding);
	void applyDrawBindings(const RHI::GfxDrawBindings &bindings, uint32_t program, bool forceGammaDisable = false);
	void renderQuadClear(const RHI::GfxClearParams &clear, const RHI::GfxViewport &viewport, uint32_t targetW, uint32_t targetH, bool flipY);
	void uploadCanonicalData(const void *vertices, size_t vertexBytes, const void *indices, size_t indexBytes);
	void ensureWireframeIndexBuffer(uint32_t primCount, uint32_t topology, const void *rawIndices, uint32_t indexSize, uint32_t indexStart, int32_t baseVertex);

	intptr_t m_context = 0;
	std::string *m_externalErrorSink = nullptr;
	std::string m_lastError;
	RHI::GfxAdapterInfo m_cachedAdapterInfo;
	RHI::GfxSwapchainDesc m_swapchain;
	bool m_deviceReady = false;
	bool m_contextLost = false;
	bool m_s3tcSupported = false;
	bool m_anisoSupported = false;
	float m_maxAnisotropy = 1.0f;

	WebGLShaderPrograms m_shaders;
	uint32_t m_canonicalVao = 0u;
	uint32_t m_canonicalVbo = 0u;
	uint32_t m_canonicalIbo = 0u;
	size_t m_canonicalVboCapacity = 0u;
	size_t m_canonicalIboCapacity = 0u;

	uint32_t m_gpuVao = 0u;
	uint32_t m_defaultAttrVbo = 0u;
	uint32_t m_wireframeIbo = 0u;
	size_t m_wireframeIboCapacity = 0u;

	std::vector<ScratchPoolEntry> m_discardVboPool;
	size_t m_discardVboCursor = 0u;
	std::vector<ScratchPoolEntry> m_discardIboPool;
	size_t m_discardIboCursor = 0u;

	uint32_t m_vsUbo = 0u;
	uint32_t m_psUbo = 0u;
	uint32_t m_vsCustomUbo = 0u;
	uint32_t m_psCustomUbo = 0u;

	uint32_t m_whiteTexture = 0u;
	uint32_t m_gammaTexture = 0u;
	bool m_gammaEnabled = false;

	uint32_t m_offscreenFbo = 0u;
	uint32_t m_copySrcFbo = 0u;
	uint32_t m_copyDstFbo = 0u;
	uint32_t m_msaaFbo = 0u;
	uint32_t m_msaaColorRbo = 0u;
	uint32_t m_msaaDepthRbo = 0u;
	uint32_t m_msaaW = 0u;
	uint32_t m_msaaH = 0u;
	uint32_t m_msaaSamples = 0u;
	uint32_t m_activeFbo = 0u;
	bool m_activeOffscreen = false;
	uint32_t m_targetWidth = 1024u;
	uint32_t m_targetHeight = 768u;
	RHI::GfxRenderTargetBinding m_activeTarget;
	bool m_hasActiveTarget = false;
	RHI::GfxViewport m_currentViewport;
	bool m_viewportValid = false;

	struct CachedProgram
	{
		uint32_t program = 0u;
		int32_t flipYLoc = -1;
	};

	struct CachedGpuAttrib
	{
		uint32_t vbGl = 0u;
		int32_t comps = 0;
		uint32_t type = 0u;
		uint8_t normalized = 0u;
		uint32_t stride = 0u;
		size_t byteOffset = 0u;
		bool valid = false;
	};

	std::vector<TextureSlot> m_textureSlots;
	std::vector<uint32_t> m_freeTextureSlots;
	std::vector<BufferSlot> m_bufferSlots;
	std::vector<uint32_t> m_freeBufferSlots;
	std::unordered_map<RHI::PixelShaderHandle, CustomPixelShader> m_pixelShaders;
	std::unordered_map<RHI::VertexShaderHandle, CustomVertexShader> m_vertexShaders;
	std::unordered_map<uint64_t, uint32_t> m_samplerCache;
	std::unordered_map<uint64_t, uint32_t> m_depthRboCache;
	std::unordered_map<ProgramCacheKey, CachedProgram, ProgramCacheKeyHash> m_programCache;

	RHI::PixelShaderHandle m_nextPixelShaderHandle = 1u;
	RHI::VertexShaderHandle m_nextVertexShaderHandle = 1u;

	// Cached GL state
	bool m_contextCurrent = false;
	uint32_t m_boundProgram = 0u;
	uint32_t m_boundVao = 0u;
	uint32_t m_boundArrayBuffer = 0u;
	uint32_t m_gpuVaoBoundIbo = 0u;
	uint16_t m_gpuVaoEnabledMask = 0u;
	std::array<CachedGpuAttrib, 16> m_gpuVaoAttribs = {};
	std::array<uint32_t, 5> m_boundTextures = {};
	std::array<uint32_t, 4> m_boundSamplers = {};
	bool m_stateValid = false;
	RHI::GfxPipelineState m_cachedPipeline;
	bool m_cachedFlipWinding = false;
	bool m_hasLastVertexBlock = false;
	uint32_t m_lastVertexUniformVersion = 0u;
	uint32_t m_lastVertexFvfFlags = 0u;
	bool m_lastVertexFlipY = true;
	WebGLVertexUniformBlock m_lastVertexBlock = {};
	bool m_hasLastCombinerBlock = false;
	uint32_t m_lastCombinerVersion = 0u;
	bool m_lastCombinerGamma = false;
	WebGLCombinerUniformBlock m_lastCombinerBlock = {};
	bool m_hasLastVsCustomBlock = false;
	WebGLVsCustomConstantsBlock m_lastVsCustomBlock = {};
	bool m_hasLastPsCustomBlock = false;
	WebGLPsConstantsBlock m_lastPsCustomBlock = {};

	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Optional EXT_disjoint_timer_query_webgl2 state for DRS
	bool m_timerQuerySupported = false;
	static constexpr uint32_t kGpuTimerSlots = 3u;
	std::array<uint32_t, kGpuTimerSlots> m_gpuTimerQueries = {};
	std::array<uint64_t, kGpuTimerSlots> m_gpuTimerSeq = {};
	std::array<bool, kGpuTimerSlots> m_gpuTimerActive = {};
	uint32_t m_gpuTimerWriteIdx = 0u;
	bool m_gpuTimerFrameOpen = false;
	uint64_t m_nextGpuTimerSeq = 1u;
	uint64_t m_lastGpuFrameTimeNs = 0u;
	uint64_t m_lastGpuFrameSeq = 0u;
};

} // namespace WebGL
} // namespace Graphics
} // namespace GeneralsX
