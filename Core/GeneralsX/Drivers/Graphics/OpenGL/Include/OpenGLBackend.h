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
//  OpenGLBackend.h
//  IGfxBackend implementation backed by native OpenGL 3.3 Core via SDL3
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3A OpenGL 3.3 Core backend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GLFunctions.h"
#include "GLShaders.h"
#include "GraphicsDriver/IGfxBackend.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct SDL_Window;
struct SDL_GLContextState;
using SDL_GLContext = SDL_GLContextState *;

namespace GeneralsX
{
namespace Graphics
{
namespace OpenGL
{

bool probeOpenGLSupport(char *reasonBuffer, size_t reasonSize);

class OpenGLBackend final : public RHI::IGfxBackend
{
public:
	explicit OpenGLBackend(std::string *externalErrorSink = nullptr);
	~OpenGLBackend() override;

	bool initializeAdapter() override;
	RHI::GfxAdapterInfo queryAdapterInfo() const override;

	bool createDevice(const RHI::GfxSwapchainDesc &desc) override;
	void destroyDevice() override;
	bool resetDevice(const RHI::GfxSwapchainDesc &desc) override;
	bool canSubmitFrame() const override;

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

	static bool canSubmitFrameActive();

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
	void *mapBuffer(
		RHI::BufferHandle handle,
		uint32_t offsetBytes,
		uint32_t sizeBytes,
		RHI::GfxBufferUpdateMode mode) override;
	void unmapBuffer(RHI::BufferHandle handle) override;
	bool drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw) override;
	bool drawGpuBillboards(const RHI::GfxBillboardDrawDesc &draw) override;

	bool present() override;
	uint64_t queryLastGpuFrameTimeNs() const override;
	uint64_t queryLastGpuFrameSample(uint64_t *outSeq) const override;

	const std::string &lastError() const { return m_lastError; }

private:
	struct GLTextureResource
	{
		GLuint id = 0;
		RHI::GfxTextureDesc desc;
	};

	struct GLBufferResource
	{
		GLuint id = 0;
		GLenum target = kGL_ARRAY_BUFFER;
		GLenum usageHint = kGL_STATIC_DRAW;
		bool mapped = false;
		RHI::GfxBufferDesc desc;
	};

	struct GLCustomPixelShader
	{
		GLuint fragShader = 0;
	};

	struct GLCustomVertexShader
	{
		GLuint vertShader = 0;
		std::vector<GLVsInputElement> inputs;
	};

	struct GLSamplerKey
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

		bool operator==(const GLSamplerKey &o) const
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

	struct GLSamplerKeyHash
	{
		size_t operator()(const GLSamplerKey &k) const noexcept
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

	struct GLTextureSlot
	{
		bool alive = false;
		GLTextureResource res;
	};

	struct GLBufferSlot
	{
		bool alive = false;
		GLBufferResource res;
	};

	struct GLCustomProgramEntry
	{
		GLuint program = 0u;
		GLint flipYLoc = -1;
		float lastFlipY = 0.0f;
	};

	GLTextureResource *findTexture(RHI::TextureHandle handle);
	const GLTextureResource *findTexture(RHI::TextureHandle handle) const;
	RHI::TextureHandle allocTextureSlot(const GLTextureResource &res);
	GLBufferResource *findBuffer(RHI::BufferHandle handle);
	RHI::BufferHandle allocBufferSlot(const GLBufferResource &res);
	void waitForSync(GLsync sync);
	void allocateStreamingRings();
	void releasePersistentRingMappings();
	void growPersistentCanonicalBuffer(bool isIndex, size_t neededBytes);

	void setLastError(const std::string &err);
	void refreshFramebufferPixelSize();
	void resetStateCache();
	bool ensureCurrentContext() const;
	bool ensureMsaaFramebuffer(uint32_t width, uint32_t height, uint32_t samples);
	void resolveMsaaBackbufferIfNeeded();
	GLuint ensureOffscreenDepthRBO(uint32_t width, uint32_t height);
	void applyViewport(const RHI::GfxViewport &viewport);
	void applyScissorRect(int x, int y, int width, int height);
	void applyPipelineAndBindings(const RHI::GfxPipelineState &pipeline, const RHI::GfxDrawBindings &bindings, bool forceGammaDisable = false);
	void uploadRingUbo(GLuint ubo, uint8_t *mappedBase, uint32_t bindingIndex, size_t ringSize, size_t &offset, const void *data, size_t size);
	GLuint getOrCreateSampler(const RHI::GfxSamplerState &state);
	GLuint getOrCreateProgram(RHI::VertexShaderHandle vsHandle, RHI::PixelShaderHandle psHandle, uint8_t instancingMode = 0u, uint8_t combinerVariant = 0u);
	GLuint getOrCreateCanonicalVariantProgram(uint8_t combinerVariant, GLint &outFlipYLoc, float *&outLastFlipY);

	std::string *m_externalErrorSink = nullptr;
	SDL_Window *m_window     = nullptr;
	SDL_GLContext m_context  = nullptr;
	GLFunctionTable m_gl;
	GLCapabilities m_caps;
	GLShaderPrograms m_shaders;
	RHI::GfxSwapchainDesc m_swapchain;
	RHI::GfxAdapterInfo m_cachedAdapterInfo;
	std::string m_lastError;

	static constexpr uint32_t kPersistentRingFrames = 3u;
	bool m_usePersistentRings = false;
	uint32_t m_ringFrameIndex = 0u;
	std::array<GLsync, kPersistentRingFrames> m_ringFences = {};

	GLuint m_canonicalVAO       = 0;
	GLuint m_canonicalVBO       = 0;
	GLuint m_canonicalIBO       = 0;
	GLuint m_instanceVBO        = 0;
	uint8_t *m_canonicalVboMapped = nullptr;
	uint8_t *m_canonicalIboMapped = nullptr;
	uint8_t *m_instanceVboMapped  = nullptr;
	size_t m_canonicalVBOSize   = 0;
	size_t m_canonicalIBOSize   = 0;
	size_t m_instanceVBOSize    = 0;
	size_t m_canonicalVertexCursor = 0;
	size_t m_canonicalIndexCursor  = 0;
	size_t m_instanceCursor        = 0;

	GLuint m_ffpVAO            = 0;
	GLuint m_ffpInstancedVAO   = 0;
	GLuint m_ffpBillboardVAO   = 0;
	GLuint m_customVsVAO       = 0;
	GLuint m_vertexUBO         = 0;
	GLuint m_combinerUBO       = 0;
	GLuint m_vsCustomUBO       = 0;
	GLuint m_psConstUBO        = 0;
	uint8_t *m_vertexUboMapped   = nullptr;
	uint8_t *m_combinerUboMapped = nullptr;
	uint8_t *m_vsCustomUboMapped = nullptr;
	uint8_t *m_psConstUboMapped  = nullptr;
	size_t m_uboAlignment      = 256u;
	size_t m_vertexUboOffset   = 0u;
	size_t m_combinerUboOffset = 0u;
	size_t m_vsCustomUboOffset = 0u;
	size_t m_psConstUboOffset  = 0u;
	GLuint m_whiteTexture      = 0;
	GLuint m_gammaTexture      = 0;
	GLuint m_defaultSampler    = 0;
	bool m_gammaEnabled        = false;

	GLuint m_offscreenFBO    = 0;
	GLuint m_readbackFBO     = 0;
	std::unordered_map<uint64_t, GLuint> m_offscreenDepthRBOs;
	std::unordered_set<uint64_t> m_validatedOffscreenFboKeys;

	GLuint m_msaaFBO           = 0;
	GLuint m_msaaColorRBO      = 0;
	GLuint m_msaaDepthRBO      = 0;
	uint32_t m_msaaWidth       = 0u;
	uint32_t m_msaaHeight      = 0u;
	uint32_t m_msaaSamples     = 0u;
	bool m_msaaDirty           = false;

	bool m_activeOffscreen   = false;
	bool m_passInitialized   = false;
	RHI::TextureHandle m_boundColorTarget = RHI::kInvalidTexture;
	uint32_t m_boundColorMip = 0u;
	RHI::TextureHandle m_boundDepthTarget = RHI::kInvalidTexture;
	uint32_t m_boundDepthMip = 0u;
	bool m_boundUseDefaultDepth = false;
	bool m_viewportValid     = false;
	int m_cachedFbWidth      = 0;
	int m_cachedFbHeight     = 0;
	bool m_fbSizeRefreshedThisFrame = false;
	uint32_t m_targetWidth   = 1024u;
	uint32_t m_targetHeight  = 768u;
	RHI::GfxViewport m_currentViewport;

	bool m_stateCacheValid             = false;
	RHI::GfxPipelineState m_cachedPipeline;
	GLenum m_cachedFrontFace           = 0u;
	GLuint m_boundProgram              = 0u;
	GLuint m_boundVAO                  = 0u;
	uint32_t m_activeTexUnit           = 0xFFFFFFFFu;
	std::array<GLuint, 5> m_boundTextures = {};
	std::array<GLuint, 5> m_boundSamplers = {};

	bool m_ffpAttribsValid             = false;
	GLuint m_boundFfpVB                = 0u;
	GLuint m_boundFfpIB                = 0u;
	uint32_t m_boundFfpOffset          = 0u;
	RHI::GfxVertexLayout m_boundFfpLayout;

	bool m_instFfpAttribsValid         = false;
	GLuint m_boundInstFfpVB            = 0u;
	GLuint m_boundInstFfpIB            = 0u;
	uint32_t m_boundInstFfpOffset      = 0u;
	RHI::GfxVertexLayout m_boundInstFfpLayout;

	bool m_customVsAttribsValid        = false;
	GLuint m_boundCustomVB             = 0u;
	GLuint m_boundCustomIB             = 0u;
	uint32_t m_boundCustomOffset       = 0u;
	RHI::VertexShaderHandle m_boundCustomVsHandle = RHI::kInvalidVertexShader;
	uint32_t m_boundCustomStride       = 0u;

	float m_lastCanonicalFlipY         = 0.0f;
	float m_lastCanonicalVariantFlipY[4] = {};
	bool m_hasLastCombinerBlock        = false;
	uint32_t m_lastCombinerVersion     = 0u;
	bool m_lastCombinerGamma           = false;
	GLCombinerUniformBlock m_lastCombinerBlock = {};
	bool m_hasLastPsConstBlock         = false;
	GLPsConstantsBlock m_lastPsConstBlock = {};
	bool m_hasLastVsCustomBlock        = false;
	GLVsCustomConstantsBlock m_lastVsCustomBlock = {};
	bool m_hasLastVertexBlock          = false;
	uint64_t m_lastVertexUniformVersion = 0u;
	uint32_t m_lastVertexFvfFlags      = 0u;
	bool m_lastVertexFlipY             = false;
	float m_lastVertexFbW              = 0.0f;
	float m_lastVertexFbH              = 0.0f;
	GLVertexUniformBlock m_lastVertexBlock = {};

	std::vector<GLTextureSlot> m_textureSlots;
	std::vector<RHI::TextureHandle> m_freeTextureHandles;
	std::vector<GLBufferSlot> m_bufferSlots;
	std::vector<RHI::BufferHandle> m_freeBufferHandles;
	std::unordered_map<RHI::PixelShaderHandle, GLCustomPixelShader> m_pixelShaders;
	std::unordered_map<RHI::VertexShaderHandle, GLCustomVertexShader> m_vertexShaders;
	std::unordered_map<uint64_t, GLCustomProgramEntry> m_customPrograms;
	std::unordered_map<GLSamplerKey, GLuint, GLSamplerKeyHash> m_samplers;
	RHI::PixelShaderHandle m_nextPixelShaderHandle = 1;
	RHI::VertexShaderHandle m_nextVertexShaderHandle = 1;
	bool m_deviceReady                     = false;
	static constexpr uint32_t kGpuTimerSlots = 3u;
	std::array<GLuint, kGpuTimerSlots> m_gpuTimerQueries = {};
	std::array<uint64_t, kGpuTimerSlots> m_gpuTimerSeq = {};
	std::array<bool, kGpuTimerSlots> m_gpuTimerActive = {};
	uint32_t m_gpuTimerWriteIdx            = 0u;
	bool m_gpuTimerFrameOpen               = false;
	uint64_t m_nextGpuTimerSeq             = 1u;
	uint64_t m_lastGpuFrameTimeNs          = 0u;
	uint64_t m_lastGpuFrameSeq             = 0u;
};

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
