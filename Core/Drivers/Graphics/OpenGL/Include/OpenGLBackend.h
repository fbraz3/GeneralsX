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
#include <cstdint>
#include <string>
#include <unordered_map>

struct SDL_Window;
struct SDL_GLContextState;
using SDL_GLContext = SDL_GLContextState *;

namespace GeneralsX
{
namespace Graphics
{
namespace OpenGL
{

class OpenGLBackend final : public RHI::IGfxBackend
{
public:
	OpenGLBackend() = default;
	~OpenGLBackend() override;

	bool initializeAdapter() override;
	RHI::GfxAdapterInfo queryAdapterInfo() const override;

	bool createDevice(const RHI::GfxSwapchainDesc &desc) override;
	void destroyDevice() override;
	bool resetDevice(const RHI::GfxSwapchainDesc &desc) override;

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
		RHI::GfxBufferDesc desc;
	};

	void refreshFramebufferPixelSize();
	void resetStateCache();
	void applyViewport(const RHI::GfxViewport &viewport);
	void applyPipelineAndBindings(const RHI::GfxPipelineState &pipeline, const RHI::GfxDrawBindings &bindings);
	void uploadRingUbo(GLuint ubo, uint32_t bindingIndex, size_t ringSize, size_t &offset, const void *data, size_t size);
	GLuint getOrCreateSampler(const RHI::GfxSamplerState &state);
	bool ensureOffscreenDepthRBO(uint32_t width, uint32_t height);

	SDL_Window *m_window     = nullptr;
	SDL_GLContext m_context  = nullptr;
	GLFunctionTable m_gl;
	GLCapabilities m_caps;
	GLShaderPrograms m_shaders;
	RHI::GfxSwapchainDesc m_swapchain;
	RHI::GfxAdapterInfo m_cachedAdapterInfo;
	std::string m_lastError;

	GLuint m_canonicalVAO       = 0;
	GLuint m_canonicalVBO       = 0;
	GLuint m_canonicalIBO       = 0;
	size_t m_canonicalVBOSize   = 0;
	size_t m_canonicalIBOSize   = 0;
	size_t m_canonicalVertexCursor = 0;
	size_t m_canonicalIndexCursor  = 0;

	GLuint m_ffpVAO          = 0;
	GLuint m_vertexUBO       = 0;
	GLuint m_combinerUBO     = 0;
	size_t m_uboAlignment    = 256u;
	size_t m_vertexUboOffset = 0u;
	size_t m_combinerUboOffset = 0u;
	GLuint m_whiteTexture    = 0;

	GLuint m_offscreenFBO    = 0;
	GLuint m_offscreenDepthRBO = 0;
	uint32_t m_offscreenDepthW = 0;
	uint32_t m_offscreenDepthH = 0;

	bool m_activeOffscreen   = false;
	bool m_passInitialized   = false;
	RHI::TextureHandle m_boundColorTarget = RHI::kInvalidTexture;
	uint32_t m_boundColorMip = 0u;
	RHI::TextureHandle m_boundDepthTarget = RHI::kInvalidTexture;
	uint32_t m_boundDepthMip = 0u;
	bool m_viewportValid     = false;
	int m_cachedFbWidth      = 0;
	int m_cachedFbHeight     = 0;
	uint32_t m_targetWidth   = 1024u;
	uint32_t m_targetHeight  = 768u;
	RHI::GfxViewport m_currentViewport;

	bool m_stateCacheValid             = false;
	RHI::GfxPipelineState m_cachedPipeline;
	GLenum m_cachedFrontFace           = 0u;
	GLuint m_boundProgram              = 0u;
	GLuint m_boundVAO                  = 0u;
	uint32_t m_activeTexUnit           = 0xFFFFFFFFu;
	std::array<GLuint, 4> m_boundTextures = {};
	std::array<GLuint, 4> m_boundSamplers = {};

	bool m_ffpAttribsValid             = false;
	GLuint m_boundFfpVB                = 0u;
	GLuint m_boundFfpIB                = 0u;
	uint32_t m_boundFfpOffset          = 0u;
	RHI::GfxVertexLayout m_boundFfpLayout;

	float m_lastCanonicalFlipY         = 0.0f;
	bool m_hasLastCombinerUniforms     = false;
	RHI::GfxCombinerUniforms m_lastCombinerUniforms = {};
	bool m_hasLastVertexBlock          = false;
	GLVertexUniformBlock m_lastVertexBlock = {};

	std::unordered_map<RHI::TextureHandle, GLTextureResource> m_textures;
	std::unordered_map<RHI::BufferHandle, GLBufferResource> m_buffers;
	std::unordered_map<uint64_t, GLuint> m_samplers;
	RHI::TextureHandle m_nextTextureHandle = 1;
	RHI::BufferHandle m_nextBufferHandle   = 1;
	bool m_deviceReady                     = false;
};

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
