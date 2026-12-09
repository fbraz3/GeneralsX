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
//  OpenGLBackend.cpp
//  IGfxBackend implementation backed by native OpenGL 3.3 Core via SDL3
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3A OpenGL 3.3 Core backend
//
////////////////////////////////////////////////////////////////////////////////

#include "OpenGLBackend.h"

#include "GraphicsDriver/GraphicsDriver.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

namespace GeneralsX
{
namespace Graphics
{
namespace OpenGL
{
namespace
{

GLenum toGLBlendFactor(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::Zero:        return kGL_ZERO;
		case RHI::GfxBlendFactor::One:         return kGL_ONE;
		case RHI::GfxBlendFactor::SrcColor:    return kGL_SRC_COLOR;
		case RHI::GfxBlendFactor::InvSrcColor: return kGL_ONE_MINUS_SRC_COLOR;
		case RHI::GfxBlendFactor::SrcAlpha:    return kGL_SRC_ALPHA;
		case RHI::GfxBlendFactor::InvSrcAlpha: return kGL_ONE_MINUS_SRC_ALPHA;
		case RHI::GfxBlendFactor::DstAlpha:    return kGL_DST_ALPHA;
		case RHI::GfxBlendFactor::InvDstAlpha: return kGL_ONE_MINUS_DST_ALPHA;
		case RHI::GfxBlendFactor::DstColor:    return kGL_DST_COLOR;
		case RHI::GfxBlendFactor::InvDstColor: return kGL_ONE_MINUS_DST_COLOR;
		default:                               return kGL_ONE;
	}
}

GLenum toGLCompareFunc(RHI::GfxCompareFunc func)
{
	switch (func)
	{
		case RHI::GfxCompareFunc::Never:        return kGL_NEVER;
		case RHI::GfxCompareFunc::Less:         return kGL_LESS;
		case RHI::GfxCompareFunc::Equal:        return kGL_EQUAL;
		case RHI::GfxCompareFunc::LessEqual:    return kGL_LEQUAL;
		case RHI::GfxCompareFunc::Greater:      return kGL_GREATER;
		case RHI::GfxCompareFunc::NotEqual:     return kGL_NOTEQUAL;
		case RHI::GfxCompareFunc::GreaterEqual: return kGL_GEQUAL;
		default:                                return kGL_ALWAYS;
	}
}

GLenum toGLStencilOp(RHI::GfxStencilOp op)
{
	switch (op)
	{
		case RHI::GfxStencilOp::Zero:     return kGL_ZERO;
		case RHI::GfxStencilOp::Replace:  return kGL_REPLACE;
		case RHI::GfxStencilOp::IncrSat:  return kGL_INCR;
		case RHI::GfxStencilOp::DecrSat:  return kGL_DECR;
		case RHI::GfxStencilOp::Invert:   return kGL_INVERT;
		case RHI::GfxStencilOp::IncrWrap: return kGL_INCR_WRAP;
		case RHI::GfxStencilOp::DecrWrap: return kGL_DECR_WRAP;
		default:                          return kGL_KEEP;
	}
}

GLint toGLAddressMode(RHI::GfxAddressMode mode)
{
	switch (mode)
	{
		case RHI::GfxAddressMode::Mirror: return static_cast<GLint>(kGL_MIRRORED_REPEAT);
		case RHI::GfxAddressMode::Clamp:  return static_cast<GLint>(kGL_CLAMP_TO_EDGE);
		default:                          return static_cast<GLint>(kGL_REPEAT);
	}
}

GLenum toGLPrimitiveTopology(RHI::GfxPrimitiveTopology topology)
{
	switch (topology)
	{
		case RHI::GfxPrimitiveTopology::PointList:     return kGL_POINTS;
		case RHI::GfxPrimitiveTopology::LineList:      return kGL_LINES;
		case RHI::GfxPrimitiveTopology::LineStrip:     return kGL_LINE_STRIP;
		case RHI::GfxPrimitiveTopology::TriangleStrip: return kGL_TRIANGLE_STRIP;
		case RHI::GfxPrimitiveTopology::TriangleList:
		default:                                       return kGL_TRIANGLES;
	}
}

bool isCompressedGfxFormat(RHI::GfxPixelFormat format)
{
	return format == RHI::GfxPixelFormat::BC1RGBAUnorm ||
		format == RHI::GfxPixelFormat::BC2RGBAUnorm ||
		format == RHI::GfxPixelFormat::BC3RGBAUnorm;
}

GLenum toGLCompressedFormat(RHI::GfxPixelFormat format)
{
	switch (format)
	{
		case RHI::GfxPixelFormat::BC1RGBAUnorm: return kGL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
		case RHI::GfxPixelFormat::BC2RGBAUnorm: return kGL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
		case RHI::GfxPixelFormat::BC3RGBAUnorm: return kGL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
		default:                                return 0u;
	}
}

uint32_t compressedBlockSize(RHI::GfxPixelFormat format)
{
	return format == RHI::GfxPixelFormat::BC1RGBAUnorm ? 8u : 16u;
}

uint32_t fvfFlagsFromLayout(const RHI::GfxVertexLayout &layout)
{
	uint32_t flags = layout.preTransformed ? kGLFvfFlag_PreTransformed : 0u;
	for (uint32_t i = 0u; i < layout.attributeCount; ++i)
	{
		switch (layout.attributes[i].semantic)
		{
			case RHI::GfxVertexAttrSemantic::Normal:   flags |= kGLFvfFlag_HasNormal; break;
			case RHI::GfxVertexAttrSemantic::Diffuse:  flags |= kGLFvfFlag_HasDiffuse; break;
			case RHI::GfxVertexAttrSemantic::Specular: flags |= kGLFvfFlag_HasSpecular; break;
			default: break;
		}
	}
	return flags;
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

GLint attribComponentCount(RHI::GfxVertexAttrFormat format)
{
	switch (format)
	{
		case RHI::GfxVertexAttrFormat::Float1:     return 1;
		case RHI::GfxVertexAttrFormat::Float2:     return 2;
		case RHI::GfxVertexAttrFormat::Float3:     return 3;
		case RHI::GfxVertexAttrFormat::Float4:
		case RHI::GfxVertexAttrFormat::ColorBGRA8:
		default:                                   return 4;
	}
}

} // namespace

OpenGLBackend::~OpenGLBackend()
{
	destroyDevice();
}

bool OpenGLBackend::initializeAdapter()
{
	m_cachedAdapterInfo = {};
	m_cachedAdapterInfo.driverName = "OpenGL 3.3";
	m_cachedAdapterInfo.description = "OpenGL 3.3 Core";
	m_cachedAdapterInfo.vendorId = 0;
	m_cachedAdapterInfo.deviceId = 0;
	m_cachedAdapterInfo.whqlLevel = 1;
	m_cachedAdapterInfo.maxTextureSize = 4096;
	m_cachedAdapterInfo.maxAnisotropy = 16;
	m_cachedAdapterInfo.availableTextureMem = 256u * 1024u * 1024u;
	m_cachedAdapterInfo.supportsBCCompression = false;
	m_cachedAdapterInfo.supportsMSAA4x = false;
	m_cachedAdapterInfo.supportsGpuFixedFunction = true;
	m_cachedAdapterInfo.defaultDisplayMode = { 1024u, 768u, 60u };

#ifdef SAGE_USE_SDL3
	const SDL_DisplayID primaryDisplay = SDL_GetPrimaryDisplay();
	if (primaryDisplay != 0)
	{
		if (const SDL_DisplayMode *desktopMode = SDL_GetDesktopDisplayMode(primaryDisplay))
		{
			if (desktopMode->w > 0 && desktopMode->h > 0)
			{
				m_cachedAdapterInfo.defaultDisplayMode = {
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
					m_cachedAdapterInfo.displayModes.begin(),
					m_cachedAdapterInfo.displayModes.end(),
					[w, h](const RHI::GfxDisplayMode &existing) {
						return existing.width == w && existing.height == h;
					});
				if (!duplicate)
				{
					m_cachedAdapterInfo.displayModes.push_back({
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

	if (m_cachedAdapterInfo.displayModes.empty())
	{
		m_cachedAdapterInfo.displayModes = {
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

RHI::GfxAdapterInfo OpenGLBackend::queryAdapterInfo() const
{
	return m_cachedAdapterInfo;
}

bool OpenGLBackend::createDevice(const RHI::GfxSwapchainDesc &desc)
{
	destroyDevice();
	m_lastError.clear();
	m_swapchain = desc;

#ifdef SAGE_USE_SDL3
	m_window = static_cast<SDL_Window *>(GeneralsX::Graphics::getSDLWindow());
	if (!m_window && desc.nativeWindow)
	{
		m_window = static_cast<SDL_Window *>(desc.nativeWindow);
	}
	if (!m_window)
	{
		m_lastError = "No active SDL_Window available for OpenGL context creation";
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		return false;
	}

	m_context = SDL_GL_CreateContext(m_window);
	if (!m_context)
	{
		m_lastError = std::string("SDL_GL_CreateContext failed: ") + SDL_GetError();
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		return false;
	}
	if (!SDL_GL_MakeCurrent(m_window, m_context))
	{
		m_lastError = std::string("SDL_GL_MakeCurrent failed: ") + SDL_GetError();
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		SDL_GL_DestroyContext(m_context);
		m_context = nullptr;
		return false;
	}
	SDL_GL_SetSwapInterval(0);

	if (!loadGLFunctions(m_gl, m_lastError))
	{
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		destroyDevice();
		return false;
	}

	m_caps = queryGLCapabilities(m_gl);
	if (!isGLVersionAtLeast(m_caps.majorVersion, m_caps.minorVersion, 3, 3))
	{
		char buf[128] = "";
		std::snprintf(buf, sizeof(buf), "OpenGL 3.3 Core required, got %d.%d (%s)",
			m_caps.majorVersion, m_caps.minorVersion, m_caps.version.c_str());
		m_lastError = buf;
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		destroyDevice();
		return false;
	}

	m_cachedAdapterInfo.driverName = "OpenGL 3.3";
	if (!m_caps.renderer.empty())
	{
		m_cachedAdapterInfo.description = m_caps.renderer;
	}
	m_cachedAdapterInfo.maxTextureSize = static_cast<uint32_t>((std::max)(1024, m_caps.maxTextureSize));
	m_cachedAdapterInfo.maxAnisotropy = static_cast<uint32_t>((std::max)(1.0f, m_caps.maxAnisotropy));
	m_cachedAdapterInfo.supportsBCCompression = m_caps.hasS3TC;
	m_cachedAdapterInfo.supportsMSAA4x = false;
	m_cachedAdapterInfo.supportsGpuFixedFunction = true;

	if (!createGLShaderPrograms(m_gl, m_shaders, m_lastError))
	{
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		destroyDevice();
		return false;
	}

	m_gl.GenVertexArrays(1, &m_canonicalVAO);
	m_gl.GenBuffers(1, &m_canonicalVBO);
	m_gl.GenBuffers(1, &m_canonicalIBO);
	m_gl.BindVertexArray(m_canonicalVAO);
	m_gl.BindBuffer(kGL_ARRAY_BUFFER, m_canonicalVBO);
	const GLsizei canonicalStride = static_cast<GLsizei>(sizeof(RHI::GfxCanonicalVertex));
	m_gl.EnableVertexAttribArray(0);
	m_gl.VertexAttribPointer(0, 4, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, position)));
	m_gl.EnableVertexAttribArray(1);
	m_gl.VertexAttribPointer(1, 4, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, color)));
	m_gl.EnableVertexAttribArray(2);
	m_gl.VertexAttribPointer(2, 2, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv)));
	m_gl.EnableVertexAttribArray(3);
	m_gl.VertexAttribPointer(3, 2, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 2));
	m_gl.EnableVertexAttribArray(4);
	m_gl.VertexAttribPointer(4, 2, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 4));
	m_gl.EnableVertexAttribArray(5);
	m_gl.VertexAttribPointer(5, 2, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 6));
	m_gl.EnableVertexAttribArray(6);
	m_gl.VertexAttribPointer(6, 1, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, fog)));

	m_gl.GenVertexArrays(1, &m_ffpVAO);
	m_gl.BindVertexArray(0);

	m_gl.GenBuffers(1, &m_vertexUBO);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, m_vertexUBO);
	m_gl.BufferData(kGL_UNIFORM_BUFFER, sizeof(GLVertexUniformBlock), nullptr, kGL_STREAM_DRAW);

	m_gl.GenBuffers(1, &m_combinerUBO);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, m_combinerUBO);
	m_gl.BufferData(kGL_UNIFORM_BUFFER, sizeof(RHI::GfxCombinerUniforms), nullptr, kGL_STREAM_DRAW);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, 0);

	m_gl.GenTextures(1, &m_whiteTexture);
	m_gl.BindTexture(kGL_TEXTURE_2D, m_whiteTexture);
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_BASE_LEVEL, 0);
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MAX_LEVEL, 0);
	const uint8_t white[4] = { 255, 255, 255, 255 };
	m_gl.PixelStorei(kGL_UNPACK_ALIGNMENT, 1);
	m_gl.TexImage2D(kGL_TEXTURE_2D, 0, static_cast<GLint>(kGL_RGBA8), 1, 1, 0, kGL_RGBA, kGL_UNSIGNED_BYTE, white);
	m_gl.BindTexture(kGL_TEXTURE_2D, 0);

	m_gl.GenFramebuffers(1, &m_offscreenFBO);

	m_activeOffscreen = false;
	m_targetWidth = m_swapchain.width ? m_swapchain.width : 1024u;
	m_targetHeight = m_swapchain.height ? m_swapchain.height : 768u;
	m_currentViewport = { 0u, 0u, m_targetWidth, m_targetHeight, 0.0f, 1.0f };
	m_deviceReady = true;

	fprintf(stderr, "INFO: OpenGL 3.3 Core backend initialized (Renderer: %s, Version: %s, S3TC: %s)\n",
		m_caps.renderer.c_str(),
		m_caps.version.c_str(),
		m_caps.hasS3TC ? "yes" : "no");
	return true;
#else
	m_lastError = "OpenGLBackend requires SAGE_USE_SDL3=ON";
	return false;
#endif
}

void OpenGLBackend::destroyDevice()
{
#ifdef SAGE_USE_SDL3
	if (m_window && m_context)
	{
		SDL_GL_MakeCurrent(m_window, m_context);
	}
#endif

	if (m_gl.BindFramebuffer) m_gl.BindFramebuffer(kGL_FRAMEBUFFER, 0);
	if (m_gl.BindVertexArray) m_gl.BindVertexArray(0);
	if (m_gl.UseProgram) m_gl.UseProgram(0);

	for (const auto &[handle, tex] : m_textures)
	{
		(void)handle;
		if (tex.id && m_gl.DeleteTextures) m_gl.DeleteTextures(1, &tex.id);
	}
	m_textures.clear();

	for (const auto &[handle, buf] : m_buffers)
	{
		(void)handle;
		if (buf.id && m_gl.DeleteBuffers) m_gl.DeleteBuffers(1, &buf.id);
	}
	m_buffers.clear();

	for (const auto &[key, samp] : m_samplers)
	{
		(void)key;
		if (samp && m_gl.DeleteSamplers) m_gl.DeleteSamplers(1, &samp);
	}
	m_samplers.clear();

	if (m_offscreenDepthRBO && m_gl.DeleteRenderbuffers)
	{
		m_gl.DeleteRenderbuffers(1, &m_offscreenDepthRBO);
		m_offscreenDepthRBO = 0;
	}
	m_offscreenDepthW = 0;
	m_offscreenDepthH = 0;

	if (m_offscreenFBO && m_gl.DeleteFramebuffers)
	{
		m_gl.DeleteFramebuffers(1, &m_offscreenFBO);
		m_offscreenFBO = 0;
	}
	if (m_whiteTexture && m_gl.DeleteTextures)
	{
		m_gl.DeleteTextures(1, &m_whiteTexture);
		m_whiteTexture = 0;
	}
	if (m_vertexUBO && m_gl.DeleteBuffers)
	{
		m_gl.DeleteBuffers(1, &m_vertexUBO);
		m_vertexUBO = 0;
	}
	if (m_combinerUBO && m_gl.DeleteBuffers)
	{
		m_gl.DeleteBuffers(1, &m_combinerUBO);
		m_combinerUBO = 0;
	}
	if (m_canonicalVBO && m_gl.DeleteBuffers)
	{
		m_gl.DeleteBuffers(1, &m_canonicalVBO);
		m_canonicalVBO = 0;
	}
	if (m_canonicalIBO && m_gl.DeleteBuffers)
	{
		m_gl.DeleteBuffers(1, &m_canonicalIBO);
		m_canonicalIBO = 0;
	}
	m_canonicalVBOSize = 0;
	m_canonicalIBOSize = 0;

	if (m_canonicalVAO && m_gl.DeleteVertexArrays)
	{
		m_gl.DeleteVertexArrays(1, &m_canonicalVAO);
		m_canonicalVAO = 0;
	}
	if (m_ffpVAO && m_gl.DeleteVertexArrays)
	{
		m_gl.DeleteVertexArrays(1, &m_ffpVAO);
		m_ffpVAO = 0;
	}

	destroyGLShaderPrograms(m_gl, m_shaders);

#ifdef SAGE_USE_SDL3
	if (m_context)
	{
		SDL_GL_DestroyContext(m_context);
		m_context = nullptr;
	}
#endif
	m_window = nullptr;
	m_deviceReady = false;
}

bool OpenGLBackend::resetDevice(const RHI::GfxSwapchainDesc &desc)
{
	if (!m_deviceReady)
	{
		return false;
	}
	m_swapchain = desc;
	if (!m_swapchain.width) m_swapchain.width = 1024u;
	if (!m_swapchain.height) m_swapchain.height = 768u;
	m_activeOffscreen = false;
	m_targetWidth = m_swapchain.width;
	m_targetHeight = m_swapchain.height;
	m_currentViewport = { 0u, 0u, m_targetWidth, m_targetHeight, 0.0f, 1.0f };
	m_gl.BindFramebuffer(kGL_FRAMEBUFFER, 0);
	applyViewport(m_currentViewport);
	return true;
}

RHI::TextureHandle OpenGLBackend::createTexture(const RHI::GfxTextureDesc &desc)
{
	if (!m_deviceReady || !desc.width || !desc.height)
	{
		return RHI::kInvalidTexture;
	}

	const bool isDepth = (desc.usage & RHI::GfxTextureUsage_DepthStencil) != 0 ||
		desc.format == RHI::GfxPixelFormat::Depth24Stencil8;
	const bool compressed = isCompressedGfxFormat(desc.format);
	if (compressed && !m_caps.hasS3TC)
	{
		return RHI::kInvalidTexture;
	}

	GLuint texId = 0;
	m_gl.GenTextures(1, &texId);
	if (!texId)
	{
		return RHI::kInvalidTexture;
	}

	const uint32_t mipLevels = (std::max)(1u, desc.mipLevels);
	m_gl.BindTexture(kGL_TEXTURE_2D, texId);
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_BASE_LEVEL, 0);
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MAX_LEVEL, static_cast<GLint>(mipLevels - 1u));
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MIN_FILTER, mipLevels > 1u ? static_cast<GLint>(kGL_LINEAR_MIPMAP_LINEAR) : static_cast<GLint>(kGL_LINEAR));
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MAG_FILTER, static_cast<GLint>(kGL_LINEAR));

	for (uint32_t level = 0; level < mipLevels; ++level)
	{
		const uint32_t mipW = (std::max)(1u, desc.width >> level);
		const uint32_t mipH = (std::max)(1u, desc.height >> level);
		if (isDepth)
		{
			m_gl.TexImage2D(kGL_TEXTURE_2D, static_cast<GLint>(level), static_cast<GLint>(kGL_DEPTH24_STENCIL8),
				static_cast<GLsizei>(mipW), static_cast<GLsizei>(mipH), 0, kGL_DEPTH_STENCIL, kGL_UNSIGNED_INT_24_8, nullptr);
		}
		else if (compressed)
		{
			const GLenum glFmt = toGLCompressedFormat(desc.format);
			const uint32_t blocksW = (std::max)(1u, (mipW + 3u) / 4u);
			const uint32_t blocksH = (std::max)(1u, (mipH + 3u) / 4u);
			const GLsizei imgSize = static_cast<GLsizei>(blocksW * blocksH * compressedBlockSize(desc.format));
			std::vector<uint8_t> zeros(static_cast<size_t>(imgSize), 0);
			m_gl.CompressedTexImage2D(kGL_TEXTURE_2D, static_cast<GLint>(level), glFmt,
				static_cast<GLsizei>(mipW), static_cast<GLsizei>(mipH), 0, imgSize, zeros.data());
		}
		else
		{
			const GLenum uploadFmt = (desc.format == RHI::GfxPixelFormat::BGRA8Unorm) ? kGL_BGRA : kGL_RGBA;
			m_gl.TexImage2D(kGL_TEXTURE_2D, static_cast<GLint>(level), static_cast<GLint>(kGL_RGBA8),
				static_cast<GLsizei>(mipW), static_cast<GLsizei>(mipH), 0, uploadFmt, kGL_UNSIGNED_BYTE, nullptr);
		}
	}
	m_gl.BindTexture(kGL_TEXTURE_2D, 0);

	const RHI::TextureHandle handle = m_nextTextureHandle++;
	GLTextureResource resource;
	resource.id = texId;
	resource.desc = desc;
	resource.desc.mipLevels = mipLevels;
	m_textures.emplace(handle, resource);
	return handle;
}

void OpenGLBackend::destroyTexture(RHI::TextureHandle handle)
{
	const auto it = m_textures.find(handle);
	if (it == m_textures.end())
	{
		return;
	}
	if (it->second.id && m_gl.DeleteTextures)
	{
		m_gl.DeleteTextures(1, &it->second.id);
	}
	m_textures.erase(it);
}

bool OpenGLBackend::uploadTextureMip(
	RHI::TextureHandle handle,
	uint32_t mipLevel,
	uint32_t width,
	uint32_t height,
	const uint8_t *data,
	uint32_t rowPitch,
	uint32_t rowCount)
{
	const auto it = m_textures.find(handle);
	if (it == m_textures.end() || !it->second.id || !data || !width || !height || !rowCount)
	{
		return false;
	}
	if (mipLevel >= it->second.desc.mipLevels)
	{
		return false;
	}

	m_gl.BindTexture(kGL_TEXTURE_2D, it->second.id);
	m_gl.PixelStorei(kGL_UNPACK_ALIGNMENT, 1);

	const RHI::GfxPixelFormat format = it->second.desc.format;
	if (isCompressedGfxFormat(format))
	{
		const GLenum glFmt = toGLCompressedFormat(format);
		const uint32_t blocksW = (std::max)(1u, (width + 3u) / 4u);
		const uint32_t tightRowBytes = blocksW * compressedBlockSize(format);
		const GLsizei imageSize = static_cast<GLsizei>(tightRowBytes * rowCount);
		if (rowPitch == tightRowBytes)
		{
			m_gl.CompressedTexSubImage2D(kGL_TEXTURE_2D, static_cast<GLint>(mipLevel), 0, 0,
				static_cast<GLsizei>(width), static_cast<GLsizei>(height), glFmt, imageSize, data);
		}
		else
		{
			std::vector<uint8_t> tight(static_cast<size_t>(imageSize));
			for (uint32_t y = 0; y < rowCount; ++y)
			{
				std::memcpy(tight.data() + static_cast<size_t>(y) * tightRowBytes,
					data + static_cast<size_t>(y) * rowPitch, tightRowBytes);
			}
			m_gl.CompressedTexSubImage2D(kGL_TEXTURE_2D, static_cast<GLint>(mipLevel), 0, 0,
				static_cast<GLsizei>(width), static_cast<GLsizei>(height), glFmt, imageSize, tight.data());
		}
	}
	else
	{
		const GLenum uploadFmt = (format == RHI::GfxPixelFormat::BGRA8Unorm) ? kGL_BGRA : kGL_RGBA;
		const uint32_t tightRowBytes = width * 4u;
		if (rowPitch == tightRowBytes)
		{
			m_gl.TexSubImage2D(kGL_TEXTURE_2D, static_cast<GLint>(mipLevel), 0, 0,
				static_cast<GLsizei>(width), static_cast<GLsizei>(height), uploadFmt, kGL_UNSIGNED_BYTE, data);
		}
		else
		{
			std::vector<uint8_t> tight(static_cast<size_t>(tightRowBytes) * height);
			for (uint32_t y = 0; y < height; ++y)
			{
				std::memcpy(tight.data() + static_cast<size_t>(y) * tightRowBytes,
					data + static_cast<size_t>(y) * rowPitch, tightRowBytes);
			}
			m_gl.TexSubImage2D(kGL_TEXTURE_2D, static_cast<GLint>(mipLevel), 0, 0,
				static_cast<GLsizei>(width), static_cast<GLsizei>(height), uploadFmt, kGL_UNSIGNED_BYTE, tight.data());
		}
	}

	m_gl.BindTexture(kGL_TEXTURE_2D, 0);
	return true;
}

RHI::BufferHandle OpenGLBackend::createBuffer(const RHI::GfxBufferDesc &desc)
{
	if (!m_deviceReady || !desc.sizeBytes)
	{
		return RHI::kInvalidBuffer;
	}
	GLuint bufId = 0;
	m_gl.GenBuffers(1, &bufId);
	if (!bufId)
	{
		return RHI::kInvalidBuffer;
	}

	const GLenum target = (desc.type == RHI::GfxBufferType::Index) ? kGL_ELEMENT_ARRAY_BUFFER : kGL_ARRAY_BUFFER;
	const GLenum usage = (desc.usage == RHI::GfxBufferUsage::Dynamic) ? kGL_STREAM_DRAW : kGL_STATIC_DRAW;
	m_gl.BindBuffer(target, bufId);
	m_gl.BufferData(target, static_cast<GLsizeiptr>(desc.sizeBytes), nullptr, usage);
	m_gl.BindBuffer(target, 0);

	const RHI::BufferHandle handle = m_nextBufferHandle++;
	m_buffers.emplace(handle, GLBufferResource{ bufId, target, usage, desc });
	return handle;
}

void OpenGLBackend::destroyBuffer(RHI::BufferHandle handle)
{
	const auto it = m_buffers.find(handle);
	if (it == m_buffers.end())
	{
		return;
	}
	if (it->second.id && m_gl.DeleteBuffers)
	{
		m_gl.DeleteBuffers(1, &it->second.id);
	}
	m_buffers.erase(it);
}

bool OpenGLBackend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	const auto it = m_buffers.find(handle);
	if (it == m_buffers.end() || !it->second.id || !data || !sizeBytes)
	{
		return false;
	}
	if (static_cast<size_t>(offsetBytes) + sizeBytes > it->second.desc.sizeBytes)
	{
		return false;
	}

	const GLBufferResource &res = it->second;
	m_gl.BindBuffer(res.target, res.id);
	if (mode == RHI::GfxBufferUpdateMode::Discard && offsetBytes == 0u && sizeBytes == res.desc.sizeBytes)
	{
		m_gl.BufferData(res.target, static_cast<GLsizeiptr>(res.desc.sizeBytes), data, kGL_STREAM_DRAW);
	}
	else
	{
		if (mode == RHI::GfxBufferUpdateMode::Discard && offsetBytes == 0u)
		{
			m_gl.BufferData(res.target, static_cast<GLsizeiptr>(res.desc.sizeBytes), nullptr, kGL_STREAM_DRAW);
		}
		m_gl.BufferSubData(res.target, static_cast<GLintptr>(offsetBytes), static_cast<GLsizeiptr>(sizeBytes), data);
	}
	m_gl.BindBuffer(res.target, 0);
	return true;
}

bool OpenGLBackend::ensureOffscreenDepthRBO(uint32_t width, uint32_t height)
{
	if (!m_offscreenDepthRBO)
	{
		m_gl.GenRenderbuffers(1, &m_offscreenDepthRBO);
	}
	if (!m_offscreenDepthRBO)
	{
		return false;
	}
	if (m_offscreenDepthW != width || m_offscreenDepthH != height)
	{
		m_gl.BindRenderbuffer(kGL_RENDERBUFFER, m_offscreenDepthRBO);
		m_gl.RenderbufferStorage(kGL_RENDERBUFFER, kGL_DEPTH24_STENCIL8, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
		m_gl.BindRenderbuffer(kGL_RENDERBUFFER, 0);
		m_offscreenDepthW = width;
		m_offscreenDepthH = height;
	}
	return true;
}

void OpenGLBackend::applyViewport(const RHI::GfxViewport &viewport)
{
	m_currentViewport = viewport;
	const uint32_t logicalW = m_targetWidth ? m_targetWidth : 1u;
	const uint32_t logicalH = m_targetHeight ? m_targetHeight : 1u;

	int fbW = static_cast<int>(logicalW);
	int fbH = static_cast<int>(logicalH);
#ifdef SAGE_USE_SDL3
	if (!m_activeOffscreen && m_window)
	{
		int pixW = 0;
		int pixH = 0;
		SDL_GetWindowSizeInPixels(m_window, &pixW, &pixH);
		if (pixW > 0 && pixH > 0)
		{
			fbW = pixW;
			fbH = pixH;
		}
	}
#endif

	const double scaleX = static_cast<double>(fbW) / static_cast<double>(logicalW);
	const double scaleY = static_cast<double>(fbH) / static_cast<double>(logicalH);
	const GLint glX = static_cast<GLint>(viewport.x * scaleX);
	const GLsizei glW = static_cast<GLsizei>((std::max)(1.0, viewport.width * scaleX));
	const GLsizei glH = static_cast<GLsizei>((std::max)(1.0, viewport.height * scaleY));
	const GLint glY = m_activeOffscreen
		? static_cast<GLint>(viewport.y * scaleY)
		: static_cast<GLint>(fbH - static_cast<GLint>(viewport.y * scaleY) - glH);

	m_gl.Viewport(glX, glY, glW, glH);
	m_gl.DepthRange(static_cast<GLdouble>(viewport.minZ), static_cast<GLdouble>(viewport.maxZ));
}

bool OpenGLBackend::beginPass(
	const RHI::GfxRenderTargetBinding &target,
	const RHI::GfxViewport &viewport,
	const RHI::GfxClearParams &clear)
{
	if (!m_deviceReady)
	{
		return false;
	}

	if (target.colorTexture != RHI::kInvalidTexture)
	{
		const auto colorIt = m_textures.find(target.colorTexture);
		if (colorIt == m_textures.end() || !colorIt->second.id)
		{
			return false;
		}
		m_activeOffscreen = true;
		m_targetWidth = (std::max)(1u, colorIt->second.desc.width >> target.colorMipLevel);
		m_targetHeight = (std::max)(1u, colorIt->second.desc.height >> target.colorMipLevel);

		m_gl.BindFramebuffer(kGL_FRAMEBUFFER, m_offscreenFBO);
		m_gl.FramebufferTexture2D(kGL_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, kGL_TEXTURE_2D,
			colorIt->second.id, static_cast<GLint>(target.colorMipLevel));

		bool attachedDepth = false;
		if (target.depthTexture != RHI::kInvalidTexture)
		{
			const auto depthIt = m_textures.find(target.depthTexture);
			if (depthIt != m_textures.end() && depthIt->second.id)
			{
				m_gl.FramebufferTexture2D(kGL_FRAMEBUFFER, kGL_DEPTH_STENCIL_ATTACHMENT, kGL_TEXTURE_2D,
					depthIt->second.id, static_cast<GLint>(target.depthMipLevel));
				attachedDepth = true;
			}
		}
		if (!attachedDepth)
		{
			if (ensureOffscreenDepthRBO(m_targetWidth, m_targetHeight))
			{
				m_gl.FramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_DEPTH_STENCIL_ATTACHMENT, kGL_RENDERBUFFER, m_offscreenDepthRBO);
			}
			else
			{
				m_gl.FramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_DEPTH_STENCIL_ATTACHMENT, kGL_RENDERBUFFER, 0);
			}
		}

		if (m_gl.CheckFramebufferStatus(kGL_FRAMEBUFFER) != kGL_FRAMEBUFFER_COMPLETE)
		{
			m_gl.BindFramebuffer(kGL_FRAMEBUFFER, 0);
			m_activeOffscreen = false;
			return false;
		}
	}
	else
	{
		m_activeOffscreen = false;
		m_targetWidth = m_swapchain.width ? m_swapchain.width : 1024u;
		m_targetHeight = m_swapchain.height ? m_swapchain.height : 768u;
		m_gl.BindFramebuffer(kGL_FRAMEBUFFER, 0);
	}

	applyViewport(viewport);

	if (clear.flags != RHI::GfxClear_None)
	{
		GLbitfield mask = 0u;
		m_gl.Disable(kGL_SCISSOR_TEST);
		if (clear.flags & RHI::GfxClear_Color)
		{
			m_gl.ColorMask(kGL_TRUE, kGL_TRUE, kGL_TRUE, kGL_TRUE);
			m_gl.ClearColor(clear.color[0], clear.color[1], clear.color[2], clear.color[3]);
			mask |= kGL_COLOR_BUFFER_BIT;
		}
		if (clear.flags & RHI::GfxClear_Depth)
		{
			m_gl.DepthMask(kGL_TRUE);
			m_gl.ClearDepth(static_cast<GLdouble>(clear.depth));
			mask |= kGL_DEPTH_BUFFER_BIT;
		}
		if (clear.flags & RHI::GfxClear_Stencil)
		{
			m_gl.StencilMask(0xffu);
			m_gl.ClearStencil(static_cast<GLint>(clear.stencil));
			mask |= kGL_STENCIL_BUFFER_BIT;
		}
		if (mask != 0u)
		{
			m_gl.Clear(mask);
		}
	}

	return true;
}

void OpenGLBackend::endPass()
{
}

void OpenGLBackend::setViewport(const RHI::GfxViewport &viewport)
{
	if (!m_deviceReady)
	{
		return;
	}
	applyViewport(viewport);
}

GLuint OpenGLBackend::getOrCreateSampler(const RHI::GfxSamplerState &state)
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

	const auto existing = m_samplers.find(key);
	if (existing != m_samplers.end())
	{
		return existing->second;
	}

	GLuint samplerId = 0;
	m_gl.GenSamplers(1, &samplerId);
	if (!samplerId)
	{
		return 0;
	}

	m_gl.SamplerParameteri(samplerId, kGL_TEXTURE_WRAP_S, toGLAddressMode(state.addressU));
	m_gl.SamplerParameteri(samplerId, kGL_TEXTURE_WRAP_T, toGLAddressMode(state.addressV));

	const bool linearMag = state.anisotropic || state.magFilter == RHI::GfxFilterMode::Linear;
	const bool linearMin = state.anisotropic || state.minFilter == RHI::GfxFilterMode::Linear;
	GLint minFilter = kGL_NEAREST;
	if (state.mipDisable)
	{
		minFilter = linearMin ? static_cast<GLint>(kGL_LINEAR) : static_cast<GLint>(kGL_NEAREST);
	}
	else if (state.mipFilter == RHI::GfxFilterMode::Linear)
	{
		minFilter = linearMin ? static_cast<GLint>(kGL_LINEAR_MIPMAP_LINEAR) : static_cast<GLint>(kGL_NEAREST_MIPMAP_LINEAR);
	}
	else
	{
		minFilter = linearMin ? static_cast<GLint>(kGL_LINEAR_MIPMAP_NEAREST) : static_cast<GLint>(kGL_NEAREST_MIPMAP_NEAREST);
	}

	m_gl.SamplerParameteri(samplerId, kGL_TEXTURE_MAG_FILTER, linearMag ? static_cast<GLint>(kGL_LINEAR) : static_cast<GLint>(kGL_NEAREST));
	m_gl.SamplerParameteri(samplerId, kGL_TEXTURE_MIN_FILTER, minFilter);
	m_gl.SamplerParameteri(samplerId, kGL_TEXTURE_MIN_LOD, static_cast<GLint>(state.maxMipLevel));
	m_gl.SamplerParameteri(samplerId, kGL_TEXTURE_MAX_LOD, state.mipDisable ? static_cast<GLint>(state.maxMipLevel) : 32);

	if (m_caps.hasAnisotropy)
	{
		const float requestedAniso = state.anisotropic ? static_cast<float>(state.maxAnisotropy) : 1.0f;
		const float clampedAniso = std::clamp(requestedAniso, 1.0f, (std::max)(1.0f, m_caps.maxAnisotropy));
		m_gl.SamplerParameterf(samplerId, kGL_TEXTURE_MAX_ANISOTROPY_EXT, clampedAniso);
	}

	m_samplers.emplace(key, samplerId);
	return samplerId;
}

void OpenGLBackend::applyPipelineAndBindings(const RHI::GfxPipelineState &pipeline, const RHI::GfxDrawBindings &bindings)
{
	if (pipeline.alphaBlendEnable)
	{
		m_gl.Enable(kGL_BLEND);
		m_gl.BlendFunc(toGLBlendFactor(pipeline.srcBlend), toGLBlendFactor(pipeline.dstBlend));
	}
	else
	{
		m_gl.Disable(kGL_BLEND);
	}

	m_gl.ColorMask(
		(pipeline.colorWriteMask & RHI::GfxColorWrite_Red) ? kGL_TRUE : kGL_FALSE,
		(pipeline.colorWriteMask & RHI::GfxColorWrite_Green) ? kGL_TRUE : kGL_FALSE,
		(pipeline.colorWriteMask & RHI::GfxColorWrite_Blue) ? kGL_TRUE : kGL_FALSE,
		(pipeline.colorWriteMask & RHI::GfxColorWrite_Alpha) ? kGL_TRUE : kGL_FALSE);

	if (pipeline.depthTestEnable)
	{
		m_gl.Enable(kGL_DEPTH_TEST);
		m_gl.DepthFunc(toGLCompareFunc(pipeline.depthFunc));
	}
	else
	{
		m_gl.Enable(kGL_DEPTH_TEST);
		m_gl.DepthFunc(kGL_ALWAYS);
	}
	m_gl.DepthMask(pipeline.depthWriteEnable ? kGL_TRUE : kGL_FALSE);

	if (pipeline.cullMode == RHI::GfxCullMode::None)
	{
		m_gl.Disable(kGL_CULL_FACE);
	}
	else
	{
		m_gl.Enable(kGL_CULL_FACE);
		m_gl.FrontFace(m_activeOffscreen ? kGL_CCW : kGL_CW);
		m_gl.CullFace(pipeline.cullMode == RHI::GfxCullMode::Front ? kGL_FRONT : kGL_BACK);
	}

	if (pipeline.stencilEnable)
	{
		m_gl.Enable(kGL_STENCIL_TEST);
		m_gl.StencilFunc(toGLCompareFunc(pipeline.stencilFunc), static_cast<GLint>(pipeline.stencilRef & 0xffu), pipeline.stencilReadMask & 0xffu);
		m_gl.StencilOp(toGLStencilOp(pipeline.stencilFail), toGLStencilOp(pipeline.stencilDepthFail), toGLStencilOp(pipeline.stencilPass));
		m_gl.StencilMask(pipeline.stencilWriteMask & 0xffu);
	}
	else
	{
		m_gl.Disable(kGL_STENCIL_TEST);
		m_gl.StencilMask(0u);
	}

	for (uint32_t stage = 0; stage < 4u; ++stage)
	{
		m_gl.ActiveTexture(kGL_TEXTURE0 + stage);
		GLuint texId = m_whiteTexture;
		if (bindings.textures[stage] != RHI::kInvalidTexture)
		{
			const auto it = m_textures.find(bindings.textures[stage]);
			if (it != m_textures.end() && it->second.id)
			{
				texId = it->second.id;
			}
		}
		m_gl.BindTexture(kGL_TEXTURE_2D, texId);
		m_gl.BindSampler(stage, getOrCreateSampler(bindings.samplers[stage]));
	}

	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, m_combinerUBO);
	m_gl.BufferData(kGL_UNIFORM_BUFFER, sizeof(RHI::GfxCombinerUniforms), &bindings.uniforms, kGL_STREAM_DRAW);
	m_gl.BindBufferBase(kGL_UNIFORM_BUFFER, 1u, m_combinerUBO);
}

bool OpenGLBackend::drawVertices(
	const RHI::GfxPipelineState &pipeline,
	const RHI::GfxDrawBindings &bindings,
	const RHI::GfxCanonicalVertex *vertices,
	uint32_t vertexCount,
	const uint32_t *indices,
	uint32_t indexCount)
{
	if (!m_deviceReady || !vertices || !vertexCount)
	{
		return false;
	}

	applyPipelineAndBindings(pipeline, bindings);

	m_gl.UseProgram(m_shaders.canonicalProgram);
	if (m_shaders.canonicalFlipYLoc >= 0)
	{
		m_gl.Uniform1f(m_shaders.canonicalFlipYLoc, m_activeOffscreen ? -1.0f : 1.0f);
	}

	m_gl.BindVertexArray(m_canonicalVAO);
	const size_t vertexBytes = static_cast<size_t>(vertexCount) * sizeof(RHI::GfxCanonicalVertex);
	m_gl.BindBuffer(kGL_ARRAY_BUFFER, m_canonicalVBO);
	if (vertexBytes > m_canonicalVBOSize)
	{
		m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertexBytes), vertices, kGL_STREAM_DRAW);
		m_canonicalVBOSize = vertexBytes;
	}
	else
	{
		m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_canonicalVBOSize), nullptr, kGL_STREAM_DRAW);
		m_gl.BufferSubData(kGL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(vertexBytes), vertices);
	}

	const GLenum mode = toGLPrimitiveTopology(pipeline.topology);
	if (indices && indexCount)
	{
		const size_t indexBytes = static_cast<size_t>(indexCount) * sizeof(uint32_t);
		m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, m_canonicalIBO);
		if (indexBytes > m_canonicalIBOSize)
		{
			m_gl.BufferData(kGL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indexBytes), indices, kGL_STREAM_DRAW);
			m_canonicalIBOSize = indexBytes;
		}
		else
		{
			m_gl.BufferData(kGL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_canonicalIBOSize), nullptr, kGL_STREAM_DRAW);
			m_gl.BufferSubData(kGL_ELEMENT_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(indexBytes), indices);
		}
		m_gl.DrawElements(mode, static_cast<GLsizei>(indexCount), kGL_UNSIGNED_INT, nullptr);
	}
	else
	{
		m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, 0);
		m_gl.DrawArrays(mode, 0, static_cast<GLsizei>(vertexCount));
	}

	return true;
}

bool OpenGLBackend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw)
{
	if (!m_deviceReady || draw.vertexBuffer == RHI::kInvalidBuffer)
	{
		return false;
	}
	const auto vbIt = m_buffers.find(draw.vertexBuffer);
	if (vbIt == m_buffers.end() || !vbIt->second.id)
	{
		return false;
	}

	const bool indexed = (draw.indexBuffer != RHI::kInvalidBuffer && draw.indexCount > 0u);
	GLuint ibId = 0;
	if (indexed)
	{
		const auto ibIt = m_buffers.find(draw.indexBuffer);
		if (ibIt == m_buffers.end() || !ibIt->second.id)
		{
			return false;
		}
		ibId = ibIt->second.id;
	}

	applyPipelineAndBindings(draw.pipeline, draw.bindings);

	const uint32_t fvfFlags = fvfFlagsFromLayout(draw.vertexLayout);
	const GLVertexUniformBlock vsBlock = packVertexUniformBlock(draw.vertexUniforms, fvfFlags, m_activeOffscreen);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, m_vertexUBO);
	m_gl.BufferData(kGL_UNIFORM_BUFFER, sizeof(GLVertexUniformBlock), &vsBlock, kGL_STREAM_DRAW);
	m_gl.BindBufferBase(kGL_UNIFORM_BUFFER, 0u, m_vertexUBO);

	m_gl.UseProgram(m_shaders.ffpProgram);
	m_gl.BindVertexArray(m_ffpVAO);
	m_gl.BindBuffer(kGL_ARRAY_BUFFER, vbIt->second.id);

	std::array<bool, 8> enabledAttrs = {};
	const GLsizei stride = static_cast<GLsizei>(draw.vertexLayout.stride);
	for (uint32_t i = 0u; i < draw.vertexLayout.attributeCount; ++i)
	{
		const RHI::GfxVertexAttribute &attr = draw.vertexLayout.attributes[i];
		const uint32_t loc = attribLocationForSemantic(attr.semantic);
		if (loc >= enabledAttrs.size())
		{
			continue;
		}
		enabledAttrs[loc] = true;
		m_gl.EnableVertexAttribArray(loc);
		const GLboolean normalized = (attr.format == RHI::GfxVertexAttrFormat::ColorBGRA8) ? kGL_TRUE : kGL_FALSE;
		const GLenum glType = (attr.format == RHI::GfxVertexAttrFormat::ColorBGRA8) ? kGL_UNSIGNED_BYTE : kGL_FLOAT;
		m_gl.VertexAttribPointer(
			loc,
			attribComponentCount(attr.format),
			glType,
			normalized,
			stride,
			reinterpret_cast<const void *>(static_cast<uintptr_t>(draw.vertexOffsetBytes + attr.offset)));
	}

	for (uint32_t loc = 0; loc < enabledAttrs.size(); ++loc)
	{
		if (enabledAttrs[loc])
		{
			continue;
		}
		m_gl.DisableVertexAttribArray(loc);
		if (loc == 1u)
		{
			m_gl.VertexAttrib4f(loc, 0.0f, 0.0f, 1.0f, 0.0f);
		}
		else if (loc == 2u)
		{
			m_gl.VertexAttrib4f(loc, 1.0f, 1.0f, 1.0f, 1.0f);
		}
		else
		{
			m_gl.VertexAttrib4f(loc, 0.0f, 0.0f, 0.0f, 1.0f);
		}
	}

	const GLenum mode = toGLPrimitiveTopology(draw.pipeline.topology);
	if (indexed)
	{
		m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, ibId);
		const GLenum idxType = (draw.indexFormat == RHI::GfxIndexFormat::UInt32) ? kGL_UNSIGNED_INT : kGL_UNSIGNED_SHORT;
		const size_t idxSize = (draw.indexFormat == RHI::GfxIndexFormat::UInt32) ? 4u : 2u;
		const uintptr_t idxOffset = static_cast<uintptr_t>(draw.indexStart) * idxSize;
		if (draw.baseVertex != 0)
		{
			m_gl.DrawElementsBaseVertex(mode, static_cast<GLsizei>(draw.indexCount), idxType,
				reinterpret_cast<const void *>(idxOffset), static_cast<GLint>(draw.baseVertex));
		}
		else
		{
			m_gl.DrawElements(mode, static_cast<GLsizei>(draw.indexCount), idxType,
				reinterpret_cast<const void *>(idxOffset));
		}
	}
	else
	{
		m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, 0);
		m_gl.DrawArrays(mode, 0, static_cast<GLsizei>(draw.vertexCount));
	}

	return true;
}

bool OpenGLBackend::present()
{
	if (!m_deviceReady)
	{
		return false;
	}
#ifdef SAGE_USE_SDL3
	if (!m_window)
	{
		return false;
	}
	return SDL_GL_SwapWindow(m_window);
#else
	return false;
#endif
}

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
