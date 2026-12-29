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
//  WebGLBackend.cpp
//  IGfxBackend implementation backed by Emscripten WebGL2 (OpenGL ES 3.0)
//  GeneralsX @feature Mr. Meeseeks 12/12/2026 WebGL2 browser backend
//
////////////////////////////////////////////////////////////////////////////////

#include "WebGLBackend.h"

#ifdef __EMSCRIPTEN__
#include <GLES3/gl3.h>
#include <emscripten.h>
#include <emscripten/html5.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace GeneralsX
{
namespace Graphics
{
namespace WebGL
{
namespace
{

std::atomic<WebGLBackend *> g_activeWebGLBackend{ nullptr };

#ifdef __EMSCRIPTEN__

#ifndef GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT1_EXT 0x83F1
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT3_EXT 0x83F2
#endif
#ifndef GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
#define GL_COMPRESSED_RGBA_S3TC_DXT5_EXT 0x83F3
#endif
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif
#ifndef GL_TIME_ELAPSED_EXT
#define GL_TIME_ELAPSED_EXT 0x88BF
#endif
#ifndef GL_GPU_DISJOINT_EXT
#define GL_GPU_DISJOINT_EXT 0x8FBB
#endif

EM_BOOL onWebGLContextLost(int, const void *, void *userData)
{
	if (auto *backend = static_cast<WebGLBackend *>(userData))
	{
		backend->setContextLost(true);
	}
	return EM_TRUE;
}

EM_BOOL onWebGLContextRestored(int, const void *, void *userData)
{
	if (auto *backend = static_cast<WebGLBackend *>(userData))
	{
		backend->setContextLost(false);
	}
	return EM_TRUE;
}

GLenum toGLCompareFunc(RHI::GfxCompareFunc func)
{
	switch (func)
	{
		case RHI::GfxCompareFunc::Never:        return GL_NEVER;
		case RHI::GfxCompareFunc::Less:         return GL_LESS;
		case RHI::GfxCompareFunc::Equal:        return GL_EQUAL;
		case RHI::GfxCompareFunc::LessEqual:    return GL_LEQUAL;
		case RHI::GfxCompareFunc::Greater:      return GL_GREATER;
		case RHI::GfxCompareFunc::NotEqual:     return GL_NOTEQUAL;
		case RHI::GfxCompareFunc::GreaterEqual: return GL_GEQUAL;
		default:                                return GL_ALWAYS;
	}
}

GLenum toGLStencilOp(RHI::GfxStencilOp op)
{
	switch (op)
	{
		case RHI::GfxStencilOp::Zero:     return GL_ZERO;
		case RHI::GfxStencilOp::Replace:  return GL_REPLACE;
		case RHI::GfxStencilOp::IncrSat:  return GL_INCR;
		case RHI::GfxStencilOp::DecrSat:  return GL_DECR;
		case RHI::GfxStencilOp::Invert:   return GL_INVERT;
		case RHI::GfxStencilOp::IncrWrap: return GL_INCR_WRAP;
		case RHI::GfxStencilOp::DecrWrap: return GL_DECR_WRAP;
		default:                          return GL_KEEP;
	}
}

GLenum toGLBlendFactor(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::Zero:        return GL_ZERO;
		case RHI::GfxBlendFactor::One:         return GL_ONE;
		case RHI::GfxBlendFactor::SrcColor:    return GL_SRC_COLOR;
		case RHI::GfxBlendFactor::InvSrcColor: return GL_ONE_MINUS_SRC_COLOR;
		case RHI::GfxBlendFactor::SrcAlpha:    return GL_SRC_ALPHA;
		case RHI::GfxBlendFactor::InvSrcAlpha: return GL_ONE_MINUS_SRC_ALPHA;
		case RHI::GfxBlendFactor::DstAlpha:    return GL_DST_ALPHA;
		case RHI::GfxBlendFactor::InvDstAlpha: return GL_ONE_MINUS_DST_ALPHA;
		case RHI::GfxBlendFactor::DstColor:    return GL_DST_COLOR;
		case RHI::GfxBlendFactor::InvDstColor: return GL_ONE_MINUS_DST_COLOR;
		default:                               return GL_ONE;
	}
}

GLenum toGLBlendEquation(RHI::GfxBlendOp op)
{
	switch (op)
	{
		case RHI::GfxBlendOp::Subtract:    return GL_FUNC_SUBTRACT;
		case RHI::GfxBlendOp::RevSubtract: return GL_FUNC_REVERSE_SUBTRACT;
		case RHI::GfxBlendOp::Min:         return GL_MIN;
		case RHI::GfxBlendOp::Max:         return GL_MAX;
		case RHI::GfxBlendOp::Add:
		default:                           return GL_FUNC_ADD;
	}
}

GLint toGLWrapMode(RHI::GfxAddressMode mode)
{
	switch (mode)
	{
		case RHI::GfxAddressMode::Mirror: return GL_MIRRORED_REPEAT;
		case RHI::GfxAddressMode::Clamp:
		case RHI::GfxAddressMode::Border: return GL_CLAMP_TO_EDGE;
		default:                          return GL_REPEAT;
	}
}

GLenum toGLTopology(RHI::GfxPrimitiveTopology topology)
{
	switch (topology)
	{
		case RHI::GfxPrimitiveTopology::PointList:     return GL_POINTS;
		case RHI::GfxPrimitiveTopology::LineList:      return GL_LINES;
		case RHI::GfxPrimitiveTopology::LineStrip:     return GL_LINE_STRIP;
		case RHI::GfxPrimitiveTopology::TriangleStrip: return GL_TRIANGLE_STRIP;
		case RHI::GfxPrimitiveTopology::TriangleList:
		default:                                       return GL_TRIANGLES;
	}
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

uint32_t fvfFlagsFromLayout(const RHI::GfxVertexLayout &layout)
{
	uint32_t flags = layout.preTransformed ? kWebGLFvfFlag_PreTransformed : 0u;
	for (uint32_t i = 0u; i < layout.attributeCount; ++i)
	{
		const RHI::GfxVertexAttribute &attr = layout.attributes[i];
		switch (attr.semantic)
		{
			case RHI::GfxVertexAttrSemantic::Normal:   flags |= kWebGLFvfFlag_HasNormal; break;
			case RHI::GfxVertexAttrSemantic::Diffuse:  flags |= kWebGLFvfFlag_HasDiffuse; break;
			case RHI::GfxVertexAttrSemantic::Specular: flags |= kWebGLFvfFlag_HasSpecular; break;
			case RHI::GfxVertexAttrSemantic::TexCoord0:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kWebGLFvfFlag_Tex0Is2D;
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord1:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kWebGLFvfFlag_Tex1Is2D;
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord2:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kWebGLFvfFlag_Tex2Is2D;
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord3:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kWebGLFvfFlag_Tex3Is2D;
				break;
			default: break;
		}
	}
	return flags;
}

uint64_t makeSamplerKey(const RHI::GfxSamplerState &state)
{
	return static_cast<uint64_t>(state.addressU) |
		(static_cast<uint64_t>(state.addressV) << 3) |
		(static_cast<uint64_t>(state.magFilter) << 6) |
		(static_cast<uint64_t>(state.minFilter) << 8) |
		(static_cast<uint64_t>(state.mipFilter) << 10) |
		(static_cast<uint64_t>(state.mipDisable) << 12) |
		(static_cast<uint64_t>(state.anisotropic) << 13) |
		(static_cast<uint64_t>(state.maxMipLevel & 255u) << 14) |
		(static_cast<uint64_t>(state.maxAnisotropy & 31u) << 22);
}

uint64_t makeDepthKey(uint32_t width, uint32_t height)
{
	return (static_cast<uint64_t>(width) << 32) | static_cast<uint64_t>(height);
}

#endif

} // namespace

bool probeWebGL2Support(char *reasonBuffer, size_t reasonSize)
{
#ifdef __EMSCRIPTEN__
	// Never touch #canvas here so WebGPU/WebGL2 probing never locks the main canvas context.
	const int supported = EM_ASM_INT({
		try {
			const c = document.createElement("canvas");
			if (!c) return 0;
			const gl = c.getContext("webgl2", { failIfMajorPerformanceCaveat: false });
			if (!gl) return 0;
			const ext = gl.getExtension("WEBGL_lose_context");
			if (ext) ext.loseContext();
			return 1;
		} catch (e) {
			return 0;
		}
	});
	if (!supported)
	{
		if (reasonBuffer && reasonSize > 0u)
		{
			std::snprintf(reasonBuffer, reasonSize, "Browser does not support WebGL2");
		}
		return false;
	}
	if (reasonBuffer && reasonSize > 0u)
	{
		reasonBuffer[0] = '\0';
	}
	return true;
#else
	if (reasonBuffer && reasonSize > 0u)
	{
		std::snprintf(reasonBuffer, reasonSize, "WebGL2 requires Emscripten");
	}
	return false;
#endif
}

WebGLBackend::WebGLBackend(std::string *externalErrorSink) :
	m_externalErrorSink(externalErrorSink)
{
	g_activeWebGLBackend.store(this, std::memory_order_release);
}

WebGLBackend::~WebGLBackend()
{
	destroyDevice();
	WebGLBackend *expected = this;
	g_activeWebGLBackend.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

WebGLBackend::TextureResource *WebGLBackend::findTexture(RHI::TextureHandle handle)
{
	if (handle == RHI::kInvalidTexture || handle >= m_textureSlots.size() || !m_textureSlots[handle].alive)
	{
		return nullptr;
	}
	return &m_textureSlots[handle].resource;
}

const WebGLBackend::TextureResource *WebGLBackend::findTexture(RHI::TextureHandle handle) const
{
	if (handle == RHI::kInvalidTexture || handle >= m_textureSlots.size() || !m_textureSlots[handle].alive)
	{
		return nullptr;
	}
	return &m_textureSlots[handle].resource;
}

WebGLBackend::BufferResource *WebGLBackend::findBuffer(RHI::BufferHandle handle)
{
	if (handle == RHI::kInvalidBuffer || handle >= m_bufferSlots.size() || !m_bufferSlots[handle].alive)
	{
		return nullptr;
	}
	return &m_bufferSlots[handle].resource;
}

const WebGLBackend::BufferResource *WebGLBackend::findBuffer(RHI::BufferHandle handle) const
{
	if (handle == RHI::kInvalidBuffer || handle >= m_bufferSlots.size() || !m_bufferSlots[handle].alive)
	{
		return nullptr;
	}
	return &m_bufferSlots[handle].resource;
}

void WebGLBackend::setError(const std::string &err)
{
	m_lastError = err;
	if (m_externalErrorSink)
	{
		*m_externalErrorSink = err;
	}
}

void WebGLBackend::resetStateCache()
{
	m_boundProgram = 0u;
	m_boundVao = 0u;
	m_boundArrayBuffer = 0u;
	m_gpuVaoBoundIbo = 0u;
	m_gpuVaoEnabledMask = 0u;
	for (auto &attr : m_gpuVaoAttribs)
	{
		attr = {};
	}
	m_boundTextures.fill(0u);
	m_boundSamplers.fill(0u);
	m_stateValid = false;
	m_hasLastVertexBlock = false;
	m_lastVertexUniformVersion = 0u;
	m_hasLastCombinerBlock = false;
	m_lastCombinerVersion = 0u;
	m_lastCombinerGamma = false;
	m_hasLastVsCustomBlock = false;
	m_hasLastPsCustomBlock = false;
}

bool WebGLBackend::canSubmitFrameActive()
{
	WebGLBackend *active = g_activeWebGLBackend.load(std::memory_order_acquire);
	return active ? active->canSubmitFrame() : true;
}

bool WebGLBackend::canSubmitFrame() const
{
	if (!m_deviceReady || m_contextLost)
	{
		return false;
	}
#ifdef __EMSCRIPTEN__
	const int hidden = EM_ASM_INT({
		return (typeof document !== "undefined" && document.hidden) ? 1 : 0;
	});
	if (hidden != 0)
	{
		return false;
	}
#endif
	return true;
}

bool WebGLBackend::initializeAdapter()
{
	m_cachedAdapterInfo = {};
	m_cachedAdapterInfo.driverName = "WebGL2";
	m_cachedAdapterInfo.description = "Browser WebGL2 (OpenGL ES 3.0)";
	m_cachedAdapterInfo.whqlLevel = 1u;
	m_cachedAdapterInfo.maxTextureSize = 8192u;
	m_cachedAdapterInfo.maxAnisotropy = 16u;
	m_cachedAdapterInfo.availableTextureMem = 256u * 1024u * 1024u;
	m_cachedAdapterInfo.supportsBCCompression = false;
	m_cachedAdapterInfo.supportsMSAA4x = true;
	m_cachedAdapterInfo.supportsGpuFixedFunction = true;
	m_cachedAdapterInfo.supportsZBias = true;
	m_cachedAdapterInfo.supportsBlendOp = true;
	m_cachedAdapterInfo.supportsBorderAddress = false;
	m_cachedAdapterInfo.supportsGammaRamp = true;
	m_cachedAdapterInfo.supportsDot3 = true;
	m_cachedAdapterInfo.supportsSpecular = true;
	m_cachedAdapterInfo.supportsBgraTextures = false;
	m_cachedAdapterInfo.supportsBumpEnvMap = true;
	m_cachedAdapterInfo.defaultDisplayMode = { 1024u, 768u, 60u };
	m_cachedAdapterInfo.displayModes = {
		{ 800u, 600u, 60u },
		{ 1024u, 768u, 60u },
		{ 1280u, 720u, 60u },
		{ 1280u, 800u, 60u },
		{ 1600u, 900u, 60u },
		{ 1920u, 1080u, 60u },
	};
	return true;
}

RHI::GfxAdapterInfo WebGLBackend::queryAdapterInfo() const
{
	return m_cachedAdapterInfo;
}

#ifdef __EMSCRIPTEN__

bool WebGLBackend::createSwapchainTargets(uint32_t width, uint32_t height, uint32_t sampleCount)
{
	releaseSwapchainTargets();
	if (sampleCount >= 4u)
	{
		GLint maxSamples = 0;
		glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
		const GLsizei samples = static_cast<GLsizei>((std::min)(4, maxSamples));
		if (samples >= 2)
		{
			glGenFramebuffers(1, &m_msaaFbo);
			glGenRenderbuffers(1, &m_msaaColorRbo);
			glGenRenderbuffers(1, &m_msaaDepthRbo);

			glBindRenderbuffer(GL_RENDERBUFFER, m_msaaColorRbo);
			glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height));

			glBindRenderbuffer(GL_RENDERBUFFER, m_msaaDepthRbo);
			glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(width), static_cast<GLsizei>(height));

			glBindFramebuffer(GL_FRAMEBUFFER, m_msaaFbo);
			glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_msaaColorRbo);
			glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_msaaDepthRbo);
			const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			glBindRenderbuffer(GL_RENDERBUFFER, 0);

			if (status == GL_FRAMEBUFFER_COMPLETE)
			{
				m_msaaW = width;
				m_msaaH = height;
				m_msaaSamples = static_cast<uint32_t>(samples);
				return true;
			}
			releaseSwapchainTargets();
		}
	}
	return true;
}

void WebGLBackend::releaseSwapchainTargets()
{
	if (m_msaaFbo) { glDeleteFramebuffers(1, &m_msaaFbo); m_msaaFbo = 0u; }
	if (m_msaaColorRbo) { glDeleteRenderbuffers(1, &m_msaaColorRbo); m_msaaColorRbo = 0u; }
	if (m_msaaDepthRbo) { glDeleteRenderbuffers(1, &m_msaaDepthRbo); m_msaaDepthRbo = 0u; }
	m_msaaW = 0u;
	m_msaaH = 0u;
	m_msaaSamples = 0u;
}

bool WebGLBackend::createDevice(const RHI::GfxSwapchainDesc &desc)
{
	destroyDevice();
	m_lastError.clear();
	m_swapchain = desc;
	if (!m_swapchain.width) m_swapchain.width = 1024u;
	if (!m_swapchain.height) m_swapchain.height = 768u;

	EmscriptenWebGLContextAttributes attrs;
	emscripten_webgl_init_context_attributes(&attrs);
	attrs.majorVersion = 2;
	attrs.minorVersion = 0;
	attrs.alpha = EM_FALSE;
	attrs.depth = EM_TRUE;
	attrs.stencil = EM_TRUE;
	attrs.antialias = EM_FALSE;
	attrs.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
	attrs.preserveDrawingBuffer = EM_FALSE;
	attrs.enableExtensionsByDefault = EM_TRUE;

	m_context = emscripten_webgl_create_context("#canvas", &attrs);
	if (m_context <= 0)
	{
		setError("emscripten_webgl_create_context('#canvas') failed");
		fprintf(stderr, "ERROR: WebGLBackend - %s\n", m_lastError.c_str());
		m_context = 0;
		return false;
	}
	if (emscripten_webgl_make_context_current(m_context) != EMSCRIPTEN_RESULT_SUCCESS)
	{
		setError("emscripten_webgl_make_context_current failed");
		destroyDevice();
		return false;
	}
	m_contextCurrent = true;

	emscripten_set_canvas_element_size("#canvas", static_cast<int>(m_swapchain.width), static_cast<int>(m_swapchain.height));
	emscripten_set_webglcontextlost_callback("#canvas", this, EM_FALSE, onWebGLContextLost);
	emscripten_set_webglcontextrestored_callback("#canvas", this, EM_FALSE, onWebGLContextRestored);
	m_contextLost = false;

	m_s3tcSupported = (emscripten_webgl_enable_extension(m_context, "WEBGL_compressed_texture_s3tc") == EM_TRUE);
	m_anisoSupported = (emscripten_webgl_enable_extension(m_context, "EXT_texture_filter_anisotropic") == EM_TRUE);
	m_timerQuerySupported = (emscripten_webgl_enable_extension(m_context, "EXT_disjoint_timer_query_webgl2") == EM_TRUE);
	m_gpuTimerQueries.fill(0u);
	m_gpuTimerSeq.fill(0u);
	m_gpuTimerActive.fill(false);
	m_gpuTimerWriteIdx = 0u;
	m_gpuTimerFrameOpen = false;
	m_nextGpuTimerSeq = 1u;
	m_lastGpuFrameTimeNs = 0u;
	m_lastGpuFrameSeq = 0u;
	if (m_timerQuerySupported)
	{
		glGenQueries(static_cast<GLsizei>(kGpuTimerSlots), m_gpuTimerQueries.data());
	}

	GLint maxTexSize = 4096;
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTexSize);
	m_cachedAdapterInfo.maxTextureSize = static_cast<uint32_t>((std::max)(1024, maxTexSize));
	m_cachedAdapterInfo.supportsBCCompression = m_s3tcSupported;
	if (m_anisoSupported)
	{
		glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &m_maxAnisotropy);
		m_cachedAdapterInfo.maxAnisotropy = static_cast<uint32_t>((std::max)(1.0f, m_maxAnisotropy));
	}
	else
	{
		m_maxAnisotropy = 1.0f;
		m_cachedAdapterInfo.maxAnisotropy = 1u;
	}
	if (const char *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER)))
	{
		m_cachedAdapterInfo.description = std::string("WebGL2: ") + renderer;
	}

	std::string shaderErr;
	if (!createWebGLShaderPrograms(m_shaders, shaderErr))
	{
		setError(shaderErr);
		fprintf(stderr, "ERROR: WebGLBackend - %s\n", m_lastError.c_str());
		destroyDevice();
		return false;
	}

	glGenVertexArrays(1, &m_canonicalVao);
	glGenBuffers(1, &m_canonicalVbo);
	glGenBuffers(1, &m_canonicalIbo);
	glBindVertexArray(m_canonicalVao);
	glBindBuffer(GL_ARRAY_BUFFER, m_canonicalVbo);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(RHI::GfxCanonicalVertex), reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, position)));
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(RHI::GfxCanonicalVertex), reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, color)));
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(RHI::GfxCanonicalVertex), reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv)));
	glEnableVertexAttribArray(3);
	glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(RHI::GfxCanonicalVertex), reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 2));
	glEnableVertexAttribArray(4);
	glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, sizeof(RHI::GfxCanonicalVertex), reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 4));
	glEnableVertexAttribArray(5);
	glVertexAttribPointer(5, 2, GL_FLOAT, GL_FALSE, sizeof(RHI::GfxCanonicalVertex), reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 6));
	glEnableVertexAttribArray(6);
	glVertexAttribPointer(6, 1, GL_FLOAT, GL_FALSE, sizeof(RHI::GfxCanonicalVertex), reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, fog)));

	glGenVertexArrays(1, &m_gpuVao);
	glBindVertexArray(m_gpuVao);
	for (uint32_t loc = 0u; loc < 8u; ++loc)
	{
		if (loc == 1u)
		{
			glVertexAttrib4f(1, 0.0f, 0.0f, 1.0f, 0.0f);
		}
		else if (loc == 2u)
		{
			glVertexAttrib4f(2, 1.0f, 1.0f, 1.0f, 1.0f);
		}
		else
		{
			glVertexAttrib4f(loc, 0.0f, 0.0f, 0.0f, 1.0f);
		}
	}
	glGenBuffers(1, &m_wireframeIbo);
	m_discardVboCursor = 0u;
	m_discardIboCursor = 0u;
	glBindVertexArray(0);

	glGenBuffers(1, &m_vsUbo);
	glBindBuffer(GL_UNIFORM_BUFFER, m_vsUbo);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(WebGLVertexUniformBlock), nullptr, GL_DYNAMIC_DRAW);
	glBindBufferBase(GL_UNIFORM_BUFFER, 0u, m_vsUbo);

	glGenBuffers(1, &m_psUbo);
	glBindBuffer(GL_UNIFORM_BUFFER, m_psUbo);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(WebGLCombinerUniformBlock), nullptr, GL_DYNAMIC_DRAW);
	glBindBufferBase(GL_UNIFORM_BUFFER, 1u, m_psUbo);

	glGenBuffers(1, &m_vsCustomUbo);
	glBindBuffer(GL_UNIFORM_BUFFER, m_vsCustomUbo);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(WebGLVsCustomConstantsBlock), nullptr, GL_DYNAMIC_DRAW);
	glBindBufferBase(GL_UNIFORM_BUFFER, 2u, m_vsCustomUbo);

	glGenBuffers(1, &m_psCustomUbo);
	glBindBuffer(GL_UNIFORM_BUFFER, m_psCustomUbo);
	glBufferData(GL_UNIFORM_BUFFER, sizeof(WebGLPsConstantsBlock), nullptr, GL_DYNAMIC_DRAW);
	glBindBufferBase(GL_UNIFORM_BUFFER, 3u, m_psCustomUbo);
	glBindBuffer(GL_UNIFORM_BUFFER, 0);

	glGenTextures(1, &m_whiteTexture);
	glBindTexture(GL_TEXTURE_2D, m_whiteTexture);
	const uint8_t white[4] = { 255, 255, 255, 255 };
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

	glGenTextures(1, &m_gammaTexture);
	glBindTexture(GL_TEXTURE_2D, m_gammaTexture);
	std::array<uint8_t, 256u * 4u> identityLut = {};
	for (uint32_t i = 0u; i < 256u; ++i)
	{
		identityLut[i * 4u + 0u] = static_cast<uint8_t>(i);
		identityLut[i * 4u + 1u] = static_cast<uint8_t>(i);
		identityLut[i * 4u + 2u] = static_cast<uint8_t>(i);
		identityLut[i * 4u + 3u] = 255u;
	}
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, identityLut.data());
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glBindTexture(GL_TEXTURE_2D, 0);
	m_gammaEnabled = false;

	glGenFramebuffers(1, &m_offscreenFbo);
	glGenFramebuffers(1, &m_copySrcFbo);
	glGenFramebuffers(1, &m_copyDstFbo);

	createSwapchainTargets(m_swapchain.width, m_swapchain.height, m_swapchain.sampleCount);
	m_targetWidth = m_swapchain.width;
	m_targetHeight = m_swapchain.height;
	m_currentViewport = { 0u, 0u, m_targetWidth, m_targetHeight, 0.0f, 1.0f };
	m_viewportValid = false;
	resetStateCache();
	m_deviceReady = true;

	fprintf(stderr, "INFO: WebGL2 backend initialized (%s, %ux%u, S3TC: %s, Aniso: %s)\n",
		m_cachedAdapterInfo.description.c_str(),
		m_swapchain.width,
		m_swapchain.height,
		m_s3tcSupported ? "yes" : "no",
		m_anisoSupported ? "yes" : "no");
	return true;
}

void WebGLBackend::destroyDevice()
{
	if (m_context > 0)
	{
		emscripten_webgl_make_context_current(m_context);

		for (TextureSlot &slot : m_textureSlots)
		{
			if (slot.alive && slot.resource.glTexture)
			{
				glDeleteTextures(1, &slot.resource.glTexture);
			}
			slot.alive = false;
		}
		m_textureSlots.clear();
		m_freeTextureSlots.clear();

		for (BufferSlot &slot : m_bufferSlots)
		{
			if (slot.alive && slot.resource.glBuffer)
			{
				glDeleteBuffers(1, &slot.resource.glBuffer);
			}
			slot.alive = false;
		}
		m_bufferSlots.clear();
		m_freeBufferSlots.clear();

		for (auto &entry : m_samplerCache)
		{
			if (entry.second) glDeleteSamplers(1, &entry.second);
		}
		m_samplerCache.clear();

		for (auto &entry : m_depthRboCache)
		{
			if (entry.second) glDeleteRenderbuffers(1, &entry.second);
		}
		m_depthRboCache.clear();

		for (auto &entry : m_programCache)
		{
			if (entry.second.program) glDeleteProgram(entry.second.program);
		}
		m_programCache.clear();

		for (auto &entry : m_pixelShaders)
		{
			if (entry.second.fragShader) glDeleteShader(entry.second.fragShader);
		}
		m_pixelShaders.clear();

		for (auto &entry : m_vertexShaders)
		{
			if (entry.second.vertShader) glDeleteShader(entry.second.vertShader);
		}
		m_vertexShaders.clear();

		destroyWebGLShaderPrograms(m_shaders);
		releaseSwapchainTargets();

		if (m_offscreenFbo) { glDeleteFramebuffers(1, &m_offscreenFbo); m_offscreenFbo = 0u; }
		if (m_copySrcFbo) { glDeleteFramebuffers(1, &m_copySrcFbo); m_copySrcFbo = 0u; }
		if (m_copyDstFbo) { glDeleteFramebuffers(1, &m_copyDstFbo); m_copyDstFbo = 0u; }
		if (m_whiteTexture) { glDeleteTextures(1, &m_whiteTexture); m_whiteTexture = 0u; }
		if (m_gammaTexture) { glDeleteTextures(1, &m_gammaTexture); m_gammaTexture = 0u; }
		if (m_vsUbo) { glDeleteBuffers(1, &m_vsUbo); m_vsUbo = 0u; }
		if (m_psUbo) { glDeleteBuffers(1, &m_psUbo); m_psUbo = 0u; }
		if (m_vsCustomUbo) { glDeleteBuffers(1, &m_vsCustomUbo); m_vsCustomUbo = 0u; }
		if (m_psCustomUbo) { glDeleteBuffers(1, &m_psCustomUbo); m_psCustomUbo = 0u; }
		if (m_canonicalVao) { glDeleteVertexArrays(1, &m_canonicalVao); m_canonicalVao = 0u; }
		if (m_canonicalVbo) { glDeleteBuffers(1, &m_canonicalVbo); m_canonicalVbo = 0u; }
		if (m_canonicalIbo) { glDeleteBuffers(1, &m_canonicalIbo); m_canonicalIbo = 0u; }
		if (m_gpuVao) { glDeleteVertexArrays(1, &m_gpuVao); m_gpuVao = 0u; }
		if (m_wireframeIbo) { glDeleteBuffers(1, &m_wireframeIbo); m_wireframeIbo = 0u; }
		for (auto &entry : m_discardVboPool)
		{
			if (entry.glBuffer) glDeleteBuffers(1, &entry.glBuffer);
		}
		m_discardVboPool.clear();
		m_discardVboCursor = 0u;
		for (auto &entry : m_discardIboPool)
		{
			if (entry.glBuffer) glDeleteBuffers(1, &entry.glBuffer);
		}
		m_discardIboPool.clear();
		m_discardIboCursor = 0u;
		if (m_gpuTimerFrameOpen)
		{
			glEndQuery(GL_TIME_ELAPSED_EXT);
			m_gpuTimerFrameOpen = false;
		}
		if (m_gpuTimerQueries[0] != 0u)
		{
			glDeleteQueries(static_cast<GLsizei>(kGpuTimerSlots), m_gpuTimerQueries.data());
		}
		m_gpuTimerQueries.fill(0u);
		m_gpuTimerSeq.fill(0u);
		m_gpuTimerActive.fill(false);
		m_gpuTimerWriteIdx = 0u;
		m_nextGpuTimerSeq = 1u;
		m_timerQuerySupported = false;
		m_lastGpuFrameTimeNs = 0u;
		m_lastGpuFrameSeq = 0u;

		emscripten_webgl_destroy_context(m_context);
		m_context = 0;
	}

	m_contextCurrent = false;

	m_canonicalVboCapacity = 0u;
	m_canonicalIboCapacity = 0u;
	m_wireframeIboCapacity = 0u;
	m_activeFbo = 0u;
	m_activeOffscreen = false;
	m_hasActiveTarget = false;
	m_viewportValid = false;
	m_deviceReady = false;
	resetStateCache();
}

bool WebGLBackend::resetDevice(const RHI::GfxSwapchainDesc &desc)
{
	if (!m_deviceReady || m_context <= 0)
	{
		return false;
	}
	emscripten_webgl_make_context_current(m_context);
	m_swapchain = desc;
	if (!m_swapchain.width) m_swapchain.width = 1024u;
	if (!m_swapchain.height) m_swapchain.height = 768u;

	emscripten_set_canvas_element_size("#canvas", static_cast<int>(m_swapchain.width), static_cast<int>(m_swapchain.height));
	createSwapchainTargets(m_swapchain.width, m_swapchain.height, m_swapchain.sampleCount);
	m_targetWidth = m_swapchain.width;
	m_targetHeight = m_swapchain.height;
	m_currentViewport = { 0u, 0u, m_targetWidth, m_targetHeight, 0.0f, 1.0f };
	m_viewportValid = false;
	m_hasActiveTarget = false;
	resetStateCache();
	return true;
}

RHI::PixelShaderHandle WebGLBackend::createPixelShader(const uint32_t *bytecode, uint32_t dwordCount)
{
	if (!m_deviceReady || !bytecode || !dwordCount)
	{
		return RHI::kInvalidPixelShader;
	}
	std::string glsl;
	std::string err;
	if (!translateD3D8PixelShaderToGles3(bytecode, dwordCount, glsl, &err))
	{
		fprintf(stderr, "WARNING: WebGLBackend::createPixelShader translation failed: %s\n", err.c_str());
		return RHI::kInvalidPixelShader;
	}
	const uint32_t shader = compileWebGLShader(GL_FRAGMENT_SHADER, glsl.c_str(), err);
	if (!shader)
	{
		fprintf(stderr, "WARNING: WebGLBackend::createPixelShader compile failed: %s\n", err.c_str());
		return RHI::kInvalidPixelShader;
	}
	const RHI::PixelShaderHandle handle = m_nextPixelShaderHandle++;
	m_pixelShaders.emplace(handle, CustomPixelShader{ shader });
	return handle;
}

void WebGLBackend::destroyPixelShader(RHI::PixelShaderHandle handle)
{
	const auto it = m_pixelShaders.find(handle);
	if (it == m_pixelShaders.end())
	{
		return;
	}
	for (auto pIt = m_programCache.begin(); pIt != m_programCache.end();)
	{
		if (pIt->first.pixelShader == handle)
		{
			if (m_boundProgram == pIt->second.program) m_boundProgram = 0u;
			glDeleteProgram(pIt->second.program);
			pIt = m_programCache.erase(pIt);
		}
		else
		{
			++pIt;
		}
	}
	if (it->second.fragShader) glDeleteShader(it->second.fragShader);
	m_pixelShaders.erase(it);
}

RHI::VertexShaderHandle WebGLBackend::createVertexShader(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount)
{
	if (!m_deviceReady || !declaration || !function || !declDwordCount || !funcDwordCount)
	{
		return RHI::kInvalidVertexShader;
	}
	std::string glsl;
	std::vector<WebGLVsInputElement> inputs;
	std::string err;
	if (!translateD3D8VertexShaderToGles3(declaration, declDwordCount, function, funcDwordCount, glsl, inputs, &err))
	{
		fprintf(stderr, "WARNING: WebGLBackend::createVertexShader translation failed: %s\n", err.c_str());
		return RHI::kInvalidVertexShader;
	}
	const uint32_t shader = compileWebGLShader(GL_VERTEX_SHADER, glsl.c_str(), err);
	if (!shader)
	{
		fprintf(stderr, "WARNING: WebGLBackend::createVertexShader compile failed: %s\n", err.c_str());
		return RHI::kInvalidVertexShader;
	}
	const RHI::VertexShaderHandle handle = m_nextVertexShaderHandle++;
	m_vertexShaders.emplace(handle, CustomVertexShader{ shader, std::move(inputs) });
	return handle;
}

void WebGLBackend::destroyVertexShader(RHI::VertexShaderHandle handle)
{
	const auto it = m_vertexShaders.find(handle);
	if (it == m_vertexShaders.end())
	{
		return;
	}
	for (auto pIt = m_programCache.begin(); pIt != m_programCache.end();)
	{
		if (pIt->first.vertexShader == handle)
		{
			if (m_boundProgram == pIt->second.program) m_boundProgram = 0u;
			glDeleteProgram(pIt->second.program);
			pIt = m_programCache.erase(pIt);
		}
		else
		{
			++pIt;
		}
	}
	if (it->second.vertShader) glDeleteShader(it->second.vertShader);
	m_vertexShaders.erase(it);
}

RHI::TextureHandle WebGLBackend::createTexture(const RHI::GfxTextureDesc &desc)
{
	if (!m_deviceReady || !desc.width || !desc.height)
	{
		return RHI::kInvalidTexture;
	}
	const bool isDepth = (desc.usage & RHI::GfxTextureUsage_DepthStencil) != 0 ||
		desc.format == RHI::GfxPixelFormat::Depth24Stencil8;
	GLenum internalFormat = GL_RGBA8;
	GLenum glFormat = GL_RGBA;
	GLenum glType = GL_UNSIGNED_BYTE;
	bool compressed = false;

	if (isDepth)
	{
		internalFormat = GL_DEPTH24_STENCIL8;
		glFormat = GL_DEPTH_STENCIL;
		glType = GL_UNSIGNED_INT_24_8;
	}
	else
	{
		switch (desc.format)
		{
			case RHI::GfxPixelFormat::RGBA8Unorm:
				internalFormat = GL_RGBA8;
				glFormat = GL_RGBA;
				glType = GL_UNSIGNED_BYTE;
				break;
			case RHI::GfxPixelFormat::BC1RGBAUnorm:
				if (!m_s3tcSupported) return RHI::kInvalidTexture;
				internalFormat = GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
				compressed = true;
				break;
			case RHI::GfxPixelFormat::BC2RGBAUnorm:
				if (!m_s3tcSupported) return RHI::kInvalidTexture;
				internalFormat = GL_COMPRESSED_RGBA_S3TC_DXT3_EXT;
				compressed = true;
				break;
			case RHI::GfxPixelFormat::BC3RGBAUnorm:
				if (!m_s3tcSupported) return RHI::kInvalidTexture;
				internalFormat = GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
				compressed = true;
				break;
			default:
				return RHI::kInvalidTexture;
		}
	}

	const uint32_t mipLevels = (std::max)(1u, desc.mipLevels);
	GLuint tex = 0u;
	glGenTextures(1, &tex);
	if (!tex)
	{
		return RHI::kInvalidTexture;
	}
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(mipLevels - 1u));
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, isDepth ? GL_NEAREST : GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, isDepth ? GL_NEAREST : GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	if (isDepth)
	{
		glTexStorage2D(GL_TEXTURE_2D, static_cast<GLsizei>(mipLevels), internalFormat,
			static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height));
	}
	else if (!compressed)
	{
		for (uint32_t level = 0u; level < mipLevels; ++level)
		{
			const uint32_t lw = (std::max)(1u, desc.width >> level);
			const uint32_t lh = (std::max)(1u, desc.height >> level);
			glTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), static_cast<GLint>(internalFormat),
				static_cast<GLsizei>(lw), static_cast<GLsizei>(lh), 0, glFormat, glType, nullptr);
		}
	}
	glBindTexture(GL_TEXTURE_2D, 0);

	TextureResource res;
	res.glTexture = tex;
	res.width = desc.width;
	res.height = desc.height;
	res.mipLevels = mipLevels;
	res.format = desc.format;
	res.usage = desc.usage;
	res.internalFormat = internalFormat;
	res.glFormat = glFormat;
	res.glType = glType;
	res.compressed = compressed;
	if (m_textureSlots.empty())
	{
		m_textureSlots.emplace_back();
	}
	RHI::TextureHandle handle = RHI::kInvalidTexture;
	if (!m_freeTextureSlots.empty())
	{
		handle = m_freeTextureSlots.back();
		m_freeTextureSlots.pop_back();
	}
	else
	{
		handle = static_cast<RHI::TextureHandle>(m_textureSlots.size());
		m_textureSlots.emplace_back();
	}
	m_textureSlots[handle].alive = true;
	m_textureSlots[handle].resource = res;
	return handle;
}

void WebGLBackend::destroyTexture(RHI::TextureHandle handle)
{
	TextureResource *res = findTexture(handle);
	if (!res)
	{
		return;
	}
	for (size_t i = 0u; i < m_boundTextures.size(); ++i)
	{
		if (m_boundTextures[i] == res->glTexture)
		{
			m_boundTextures[i] = 0u;
		}
	}
	if (res->glTexture)
	{
		glDeleteTextures(1, &res->glTexture);
	}
	*res = TextureResource{};
	m_textureSlots[handle].alive = false;
	m_freeTextureSlots.push_back(handle);
}

bool WebGLBackend::uploadTextureMip(
	RHI::TextureHandle handle,
	uint32_t mipLevel,
	uint32_t width,
	uint32_t height,
	const uint8_t *data,
	uint32_t rowPitch,
	uint32_t rowCount)
{
	TextureResource *res = findTexture(handle);
	if (!res || !res->glTexture || !data || !width || !height || !rowCount)
	{
		return false;
	}
	if (mipLevel >= res->mipLevels)
	{
		return false;
	}
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, res->glTexture);
	m_boundTextures[0] = res->glTexture;
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	if (res->compressed)
	{
		const size_t dataSize = static_cast<size_t>(rowPitch) * rowCount;
		glCompressedTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(mipLevel), res->internalFormat,
			static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0,
			static_cast<GLsizei>(dataSize), data);
	}
	else
	{
		glTexSubImage2D(GL_TEXTURE_2D, static_cast<GLint>(mipLevel), 0, 0,
			static_cast<GLsizei>(width), static_cast<GLsizei>(height),
			res->glFormat, res->glType, data);
	}
	glBindTexture(GL_TEXTURE_2D, 0);
	m_boundTextures[0] = 0u;
	return true;
}

bool WebGLBackend::copyTexture(
	RHI::TextureHandle src,
	uint32_t srcMip,
	const RHI::GfxRect *srcRect,
	RHI::TextureHandle dst,
	uint32_t dstMip,
	uint32_t dstX,
	uint32_t dstY)
{
	if (!m_deviceReady || dst == RHI::kInvalidTexture)
	{
		return false;
	}
	const TextureResource *dstRes = findTexture(dst);
	if (!dstRes || !dstRes->glTexture || dstMip >= dstRes->mipLevels || dstRes->compressed)
	{
		return false;
	}

	uint32_t srcW = m_swapchain.width;
	uint32_t srcH = m_swapchain.height;
	GLuint readFbo = 0u;
	if (src != RHI::kInvalidTexture)
	{
		const TextureResource *srcRes = findTexture(src);
		if (!srcRes || !srcRes->glTexture || srcMip >= srcRes->mipLevels || srcRes->compressed)
		{
			return false;
		}
		srcW = (std::max)(1u, srcRes->width >> srcMip);
		srcH = (std::max)(1u, srcRes->height >> srcMip);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_copySrcFbo);
		glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, srcRes->glTexture, static_cast<GLint>(srcMip));
		readFbo = m_copySrcFbo;
	}
	else
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_msaaFbo ? m_msaaFbo : 0u);
	}

	const uint32_t dstW = (std::max)(1u, dstRes->width >> dstMip);
	const uint32_t dstH = (std::max)(1u, dstRes->height >> dstMip);
	const uint32_t left = srcRect ? (std::min)(srcRect->left, srcW) : 0u;
	const uint32_t top = srcRect ? (std::min)(srcRect->top, srcH) : 0u;
	const uint32_t right = srcRect ? (std::min)(srcRect->right, srcW) : srcW;
	const uint32_t bottom = srcRect ? (std::min)(srcRect->bottom, srcH) : srcH;
	if (right <= left || bottom <= top)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
		return false;
	}
	const uint32_t copyW = (std::min)(right - left, dstW > dstX ? dstW - dstX : 0u);
	const uint32_t copyH = (std::min)(bottom - top, dstH > dstY ? dstH - dstY : 0u);
	if (!copyW || !copyH)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
		return false;
	}

	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_copyDstFbo);
	glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dstRes->glTexture, static_cast<GLint>(dstMip));

	if (src == RHI::kInvalidTexture)
	{
		const GLint sy0 = static_cast<GLint>(srcH - (top + copyH));
		const GLint sy1 = static_cast<GLint>(srcH - top);
		glBlitFramebuffer(
			static_cast<GLint>(left), sy1, static_cast<GLint>(left + copyW), sy0,
			static_cast<GLint>(dstX), static_cast<GLint>(dstY), static_cast<GLint>(dstX + copyW), static_cast<GLint>(dstY + copyH),
			GL_COLOR_BUFFER_BIT, GL_NEAREST);
	}
	else
	{
		glBlitFramebuffer(
			static_cast<GLint>(left), static_cast<GLint>(top), static_cast<GLint>(left + copyW), static_cast<GLint>(top + copyH),
			static_cast<GLint>(dstX), static_cast<GLint>(dstY), static_cast<GLint>(dstX + copyW), static_cast<GLint>(dstY + copyH),
			GL_COLOR_BUFFER_BIT, GL_NEAREST);
	}

	if (readFbo) glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
	glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_activeFbo);
	return true;
}

bool WebGLBackend::readbackTexture(
	RHI::TextureHandle src,
	uint32_t srcMip,
	const RHI::GfxRect *srcRect,
	uint8_t *outBuffer,
	uint32_t outRowPitch)
{
	if (!m_deviceReady || !outBuffer || !outRowPitch)
	{
		return false;
	}

	uint32_t srcW = m_swapchain.width;
	uint32_t srcH = m_swapchain.height;
	bool flipRows = false;

	if (src != RHI::kInvalidTexture)
	{
		const TextureResource *srcRes = findTexture(src);
		if (!srcRes || !srcRes->glTexture || srcMip >= srcRes->mipLevels || srcRes->compressed)
		{
			return false;
		}
		srcW = (std::max)(1u, srcRes->width >> srcMip);
		srcH = (std::max)(1u, srcRes->height >> srcMip);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_copySrcFbo);
		glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, srcRes->glTexture, static_cast<GLint>(srcMip));
	}
	else
	{
		flipRows = true;
		if (m_msaaFbo)
		{
			glBindFramebuffer(GL_READ_FRAMEBUFFER, m_msaaFbo);
			glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
			glBlitFramebuffer(0, 0, static_cast<GLint>(srcW), static_cast<GLint>(srcH),
				0, 0, static_cast<GLint>(srcW), static_cast<GLint>(srcH), GL_COLOR_BUFFER_BIT, GL_NEAREST);
		}
		glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
	}

	const uint32_t left = srcRect ? (std::min)(srcRect->left, srcW) : 0u;
	const uint32_t top = srcRect ? (std::min)(srcRect->top, srcH) : 0u;
	const uint32_t right = srcRect ? (std::min)(srcRect->right, srcW) : srcW;
	const uint32_t bottom = srcRect ? (std::min)(srcRect->bottom, srcH) : srcH;
	if (right <= left || bottom <= top)
	{
		if (src != RHI::kInvalidTexture)
		{
			glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
		}
		glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
		glBindFramebuffer(GL_FRAMEBUFFER, m_activeFbo);
		return false;
	}

	const uint32_t w = right - left;
	const uint32_t h = bottom - top;
	std::vector<uint8_t> tmp(static_cast<size_t>(w) * h * 4u);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	const GLint readY = flipRows ? static_cast<GLint>(srcH - bottom) : static_cast<GLint>(top);
	glReadPixels(static_cast<GLint>(left), readY, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA, GL_UNSIGNED_BYTE, tmp.data());

	const size_t rowBytes = static_cast<size_t>(w) * 4u;
	for (uint32_t y = 0u; y < h; ++y)
	{
		const uint32_t srcY = flipRows ? (h - 1u - y) : y;
		std::memcpy(outBuffer + static_cast<size_t>(y) * outRowPitch, tmp.data() + static_cast<size_t>(srcY) * rowBytes, rowBytes);
	}

	if (src != RHI::kInvalidTexture)
	{
		glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
	}
	glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, m_activeFbo);
	return true;
}

void WebGLBackend::setGammaRamp(const uint16_t red[256], const uint16_t green[256], const uint16_t blue[256])
{
	if (!m_deviceReady || !m_gammaTexture || !red || !green || !blue)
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
		if (r != i || g != i || b != i) isIdentity = false;
		lut[i * 4u + 0u] = r;
		lut[i * 4u + 1u] = g;
		lut[i * 4u + 2u] = b;
		lut[i * 4u + 3u] = 255u;
	}
	m_gammaEnabled = !isIdentity;
	glBindTexture(GL_TEXTURE_2D, m_gammaTexture);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, lut.data());
	glBindTexture(GL_TEXTURE_2D, 0);
	m_hasLastCombinerBlock = false;
}

uint32_t WebGLBackend::getOrCreateDepthRenderbuffer(uint32_t width, uint32_t height)
{
	const uint64_t key = makeDepthKey(width, height);
	const auto it = m_depthRboCache.find(key);
	if (it != m_depthRboCache.end())
	{
		return it->second;
	}
	GLuint rbo = 0u;
	glGenRenderbuffers(1, &rbo);
	if (!rbo)
	{
		return 0u;
	}
	glBindRenderbuffer(GL_RENDERBUFFER, rbo);
	glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
	glBindRenderbuffer(GL_RENDERBUFFER, 0);
	m_depthRboCache.emplace(key, rbo);
	return rbo;
}

uint32_t WebGLBackend::getOrCreateSampler(const RHI::GfxSamplerState &state)
{
	const uint64_t key = makeSamplerKey(state);
	const auto it = m_samplerCache.find(key);
	if (it != m_samplerCache.end())
	{
		return it->second;
	}
	GLuint sampler = 0u;
	glGenSamplers(1, &sampler);
	if (!sampler)
	{
		return 0u;
	}
	glSamplerParameteri(sampler, GL_TEXTURE_WRAP_S, toGLWrapMode(state.addressU));
	glSamplerParameteri(sampler, GL_TEXTURE_WRAP_T, toGLWrapMode(state.addressV));
	const bool linearMag = state.anisotropic || state.magFilter == RHI::GfxFilterMode::Linear;
	const bool linearMin = state.anisotropic || state.minFilter == RHI::GfxFilterMode::Linear;
	glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, linearMag ? GL_LINEAR : GL_NEAREST);
	if (state.mipDisable)
	{
		glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, linearMin ? GL_LINEAR : GL_NEAREST);
		glSamplerParameterf(sampler, GL_TEXTURE_MIN_LOD, static_cast<float>(state.maxMipLevel));
		glSamplerParameterf(sampler, GL_TEXTURE_MAX_LOD, static_cast<float>(state.maxMipLevel));
	}
	else
	{
		const GLint minFilter = linearMin
			? (state.mipFilter == RHI::GfxFilterMode::Linear ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST)
			: (state.mipFilter == RHI::GfxFilterMode::Linear ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
		glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, minFilter);
		glSamplerParameterf(sampler, GL_TEXTURE_MIN_LOD, static_cast<float>(state.maxMipLevel));
		glSamplerParameterf(sampler, GL_TEXTURE_MAX_LOD, 1000.0f);
	}
	if (m_anisoSupported)
	{
		const float aniso = state.anisotropic
			? std::clamp(static_cast<float>(state.maxAnisotropy), 1.0f, m_maxAnisotropy)
			: 1.0f;
		glSamplerParameterf(sampler, GL_TEXTURE_MAX_ANISOTROPY_EXT, aniso);
	}
	m_samplerCache.emplace(key, sampler);
	return sampler;
}

uint32_t WebGLBackend::getOrCreateProgram(
	RHI::VertexShaderHandle vsHandle,
	RHI::PixelShaderHandle psHandle,
	bool isFfp,
	int32_t &outFlipYLoc)
{
	if (vsHandle == RHI::kInvalidVertexShader && psHandle == RHI::kInvalidPixelShader)
	{
		outFlipYLoc = isFfp ? -1 : m_shaders.canonicalFlipYLoc;
		return isFfp ? m_shaders.ffpProgram : m_shaders.canonicalProgram;
	}
	const ProgramCacheKey key{ vsHandle, psHandle, isFfp };
	const auto it = m_programCache.find(key);
	if (it != m_programCache.end())
	{
		outFlipYLoc = it->second.flipYLoc;
		return it->second.program;
	}
	uint32_t vertShader = isFfp ? m_shaders.ffpVert : m_shaders.canonicalVert;
	if (vsHandle != RHI::kInvalidVertexShader)
	{
		const auto vsIt = m_vertexShaders.find(vsHandle);
		if (vsIt != m_vertexShaders.end() && vsIt->second.vertShader)
		{
			vertShader = vsIt->second.vertShader;
		}
	}
	uint32_t fragShader = m_shaders.combinerFrag;
	if (psHandle != RHI::kInvalidPixelShader)
	{
		const auto psIt = m_pixelShaders.find(psHandle);
		if (psIt != m_pixelShaders.end() && psIt->second.fragShader)
		{
			fragShader = psIt->second.fragShader;
		}
	}
	uint32_t program = 0u;
	std::string err;
	if (!linkWebGLProgram(vertShader, fragShader, program, err))
	{
		fprintf(stderr, "WARNING: WebGLBackend::getOrCreateProgram failed: %s\n", err.c_str());
		outFlipYLoc = isFfp ? -1 : m_shaders.canonicalFlipYLoc;
		return isFfp ? m_shaders.ffpProgram : m_shaders.canonicalProgram;
	}
	const int32_t flipYLoc = (!isFfp && vsHandle == RHI::kInvalidVertexShader)
		? glGetUniformLocation(program, "u_flipY")
		: -1;
	m_programCache.emplace(key, CachedProgram{ program, flipYLoc });
	outFlipYLoc = flipYLoc;
	return program;
}

void WebGLBackend::applyViewport(const RHI::GfxViewport &viewport, uint32_t targetHeight, bool bottomUpOrigin)
{
	m_currentViewport = viewport;
	m_viewportValid = true;
	const GLint vx = static_cast<GLint>(viewport.x);
	const GLint vy = bottomUpOrigin
		? static_cast<GLint>(static_cast<int32_t>(targetHeight) - static_cast<int32_t>(viewport.y + viewport.height))
		: static_cast<GLint>(viewport.y);
	const GLsizei vw = static_cast<GLsizei>((std::max)(1u, viewport.width));
	const GLsizei vh = static_cast<GLsizei>((std::max)(1u, viewport.height));
	glViewport(vx, vy, vw, vh);
	glDepthRangef(viewport.minZ, viewport.maxZ);
}

void WebGLBackend::applyPipelineState(const RHI::GfxPipelineState &pipeline, bool flipWinding)
{
	if (!m_stateValid || pipeline.alphaBlendEnable != m_cachedPipeline.alphaBlendEnable)
	{
		if (pipeline.alphaBlendEnable) glEnable(GL_BLEND);
		else glDisable(GL_BLEND);
	}
	if (pipeline.alphaBlendEnable &&
		(!m_stateValid ||
		 !m_cachedPipeline.alphaBlendEnable ||
		 pipeline.srcBlend != m_cachedPipeline.srcBlend ||
		 pipeline.dstBlend != m_cachedPipeline.dstBlend ||
		 pipeline.blendOp != m_cachedPipeline.blendOp))
	{
		glBlendFunc(toGLBlendFactor(pipeline.srcBlend), toGLBlendFactor(pipeline.dstBlend));
		glBlendEquation(toGLBlendEquation(pipeline.blendOp));
	}
	if (!m_stateValid || pipeline.colorWriteMask != m_cachedPipeline.colorWriteMask)
	{
		glColorMask(
			(pipeline.colorWriteMask & RHI::GfxColorWrite_Red) != 0u ? GL_TRUE : GL_FALSE,
			(pipeline.colorWriteMask & RHI::GfxColorWrite_Green) != 0u ? GL_TRUE : GL_FALSE,
			(pipeline.colorWriteMask & RHI::GfxColorWrite_Blue) != 0u ? GL_TRUE : GL_FALSE,
			(pipeline.colorWriteMask & RHI::GfxColorWrite_Alpha) != 0u ? GL_TRUE : GL_FALSE);
	}

	const bool effectiveDepthWrite = pipeline.depthTestEnable && pipeline.depthWriteEnable;
	const bool prevDepthWrite = m_cachedPipeline.depthTestEnable && m_cachedPipeline.depthWriteEnable;
	if (!m_stateValid || pipeline.depthTestEnable != m_cachedPipeline.depthTestEnable)
	{
		if (pipeline.depthTestEnable) glEnable(GL_DEPTH_TEST);
		else glDisable(GL_DEPTH_TEST);
	}
	if (!m_stateValid || effectiveDepthWrite != prevDepthWrite)
	{
		glDepthMask(effectiveDepthWrite ? GL_TRUE : GL_FALSE);
	}
	if (pipeline.depthTestEnable && (!m_stateValid || pipeline.depthFunc != m_cachedPipeline.depthFunc))
	{
		glDepthFunc(toGLCompareFunc(pipeline.depthFunc));
	}

	if (!m_stateValid || pipeline.cullMode != m_cachedPipeline.cullMode || flipWinding != m_cachedFlipWinding)
	{
		if (pipeline.cullMode == RHI::GfxCullMode::None)
		{
			glDisable(GL_CULL_FACE);
		}
		else
		{
			glEnable(GL_CULL_FACE);
			glFrontFace(flipWinding ? GL_CCW : GL_CW);
			glCullFace(pipeline.cullMode == RHI::GfxCullMode::Front ? GL_FRONT : GL_BACK);
		}
	}

	if (!m_stateValid || pipeline.zBias != m_cachedPipeline.zBias)
	{
		if (pipeline.zBias != 0)
		{
			glEnable(GL_POLYGON_OFFSET_FILL);
			glPolygonOffset(0.0f, static_cast<float>(pipeline.zBias) * -2.0f);
		}
		else
		{
			glDisable(GL_POLYGON_OFFSET_FILL);
		}
	}

	if (!m_stateValid || pipeline.stencilEnable != m_cachedPipeline.stencilEnable)
	{
		if (pipeline.stencilEnable) glEnable(GL_STENCIL_TEST);
		else glDisable(GL_STENCIL_TEST);
	}
	if (pipeline.stencilEnable &&
		(!m_stateValid ||
		 !m_cachedPipeline.stencilEnable ||
		 pipeline.stencilFunc != m_cachedPipeline.stencilFunc ||
		 pipeline.stencilRef != m_cachedPipeline.stencilRef ||
		 pipeline.stencilReadMask != m_cachedPipeline.stencilReadMask ||
		 pipeline.stencilFail != m_cachedPipeline.stencilFail ||
		 pipeline.stencilDepthFail != m_cachedPipeline.stencilDepthFail ||
		 pipeline.stencilPass != m_cachedPipeline.stencilPass ||
		 pipeline.stencilWriteMask != m_cachedPipeline.stencilWriteMask))
	{
		glStencilFunc(toGLCompareFunc(pipeline.stencilFunc), static_cast<GLint>(pipeline.stencilRef & 0xffu), pipeline.stencilReadMask & 0xffu);
		glStencilOp(toGLStencilOp(pipeline.stencilFail), toGLStencilOp(pipeline.stencilDepthFail), toGLStencilOp(pipeline.stencilPass));
		glStencilMask(pipeline.stencilWriteMask & 0xffu);
	}

	m_cachedPipeline = pipeline;
	m_cachedFlipWinding = flipWinding;
	m_stateValid = true;
}

void WebGLBackend::applyDrawBindings(const RHI::GfxDrawBindings &bindings, uint32_t, bool forceGammaDisable)
{
	for (uint32_t stage = 0u; stage < 4u; ++stage)
	{
		GLuint tex = m_whiteTexture;
		if (bindings.textures[stage] != RHI::kInvalidTexture)
		{
			const TextureResource *texRes = findTexture(bindings.textures[stage]);
			if (texRes && texRes->glTexture)
			{
				tex = texRes->glTexture;
			}
			const uint32_t sampler = getOrCreateSampler(bindings.samplers[stage]);
			if (m_boundSamplers[stage] != sampler)
			{
				glBindSampler(stage, sampler);
				m_boundSamplers[stage] = sampler;
			}
		}
		if (m_boundTextures[stage] != tex)
		{
			glActiveTexture(GL_TEXTURE0 + stage);
			glBindTexture(GL_TEXTURE_2D, tex);
			m_boundTextures[stage] = tex;
		}
	}

	const bool useGamma = m_gammaEnabled && !forceGammaDisable;
	const uint32_t lutTex = useGamma ? m_gammaTexture : m_whiteTexture;
	if (m_boundTextures[4] != lutTex)
	{
		glActiveTexture(GL_TEXTURE4);
		glBindTexture(GL_TEXTURE_2D, lutTex);
		m_boundTextures[4] = lutTex;
	}

	const bool combinerVersionSkip = (m_hasLastCombinerBlock &&
		bindings.combinerVersion != 0u &&
		bindings.combinerVersion == m_lastCombinerVersion &&
		useGamma == m_lastCombinerGamma);
	if (!combinerVersionSkip)
	{
		const WebGLCombinerUniformBlock combinerBlock = packWebGLCombinerUniformBlock(bindings, useGamma);
		if (!m_hasLastCombinerBlock || std::memcmp(&combinerBlock, &m_lastCombinerBlock, sizeof(combinerBlock)) != 0)
		{
			glBindBuffer(GL_UNIFORM_BUFFER, m_psUbo);
			glBufferData(GL_UNIFORM_BUFFER, sizeof(combinerBlock), &combinerBlock, GL_STREAM_DRAW);
			m_lastCombinerBlock = combinerBlock;
			m_hasLastCombinerBlock = true;
		}
		m_lastCombinerVersion = bindings.combinerVersion;
		m_lastCombinerGamma = useGamma;
	}

	if (bindings.pixelShader != RHI::kInvalidPixelShader)
	{
		WebGLPsConstantsBlock psConsts;
		for (size_t i = 0u; i < 8u; ++i)
		{
			for (size_t c = 0u; c < 4u; ++c)
			{
				psConsts.constants[i][c] = bindings.pixelShaderConstants[i][c];
			}
		}
		if (!m_hasLastPsCustomBlock || std::memcmp(&psConsts, &m_lastPsCustomBlock, sizeof(psConsts)) != 0)
		{
			glBindBuffer(GL_UNIFORM_BUFFER, m_psCustomUbo);
			glBufferData(GL_UNIFORM_BUFFER, sizeof(psConsts), &psConsts, GL_STREAM_DRAW);
			m_lastPsCustomBlock = psConsts;
			m_hasLastPsCustomBlock = true;
		}
	}
}

void WebGLBackend::uploadCanonicalData(const void *vertices, size_t vertexBytes, const void *indices, size_t indexBytes)
{
	if (m_boundArrayBuffer != m_canonicalVbo)
	{
		glBindBuffer(GL_ARRAY_BUFFER, m_canonicalVbo);
		m_boundArrayBuffer = m_canonicalVbo;
	}
	glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertexBytes), vertices, GL_STREAM_DRAW);
	if (vertexBytes > m_canonicalVboCapacity)
	{
		m_canonicalVboCapacity = vertexBytes;
	}

	if (indices && indexBytes > 0u)
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_canonicalIbo);
		glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indexBytes), indices, GL_STREAM_DRAW);
		if (indexBytes > m_canonicalIboCapacity)
		{
			m_canonicalIboCapacity = indexBytes;
		}
	}
}

void WebGLBackend::renderQuadClear(const RHI::GfxClearParams &clear, const RHI::GfxViewport &viewport, uint32_t targetW, uint32_t targetH, bool bottomUpOrigin)
{
	RHI::GfxPipelineState clearPipe;
	clearPipe.topology = RHI::GfxPrimitiveTopology::TriangleStrip;
	clearPipe.alphaBlendEnable = false;
	clearPipe.colorWriteMask = (clear.flags & RHI::GfxClear_Color) != 0u ? RHI::GfxColorWrite_All : 0u;
	clearPipe.depthTestEnable = (clear.flags & (RHI::GfxClear_Depth | RHI::GfxClear_Stencil)) != 0u;
	clearPipe.depthWriteEnable = (clear.flags & RHI::GfxClear_Depth) != 0u;
	clearPipe.depthFunc = RHI::GfxCompareFunc::Always;
	clearPipe.cullMode = RHI::GfxCullMode::None;
	clearPipe.stencilEnable = (clear.flags & RHI::GfxClear_Stencil) != 0u;
	clearPipe.stencilFunc = RHI::GfxCompareFunc::Always;
	clearPipe.stencilFail = RHI::GfxStencilOp::Keep;
	clearPipe.stencilDepthFail = RHI::GfxStencilOp::Keep;
	clearPipe.stencilPass = RHI::GfxStencilOp::Replace;
	clearPipe.stencilReadMask = 0xffu;
	clearPipe.stencilWriteMask = 0xffu;
	clearPipe.stencilRef = clear.stencil & 0xffu;

	RHI::GfxDrawBindings clearBind;
	clearBind.uniforms.colorOp0 = 2u;
	clearBind.uniforms.colorArg10 = 0u;
	clearBind.uniforms.alphaOp0 = 2u;
	clearBind.uniforms.alphaArg10 = 0u;
	clearBind.uniforms.colorOp1 = 1u;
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

	if (m_boundProgram != m_shaders.canonicalProgram)
	{
		glUseProgram(m_shaders.canonicalProgram);
		m_boundProgram = m_shaders.canonicalProgram;
	}
	if (m_shaders.canonicalFlipYLoc >= 0)
	{
		glUniform1f(m_shaders.canonicalFlipYLoc, 1.0f);
	}
	glViewport(0, 0, static_cast<GLsizei>(targetW), static_cast<GLsizei>(targetH));
	applyPipelineState(clearPipe, false);
	applyDrawBindings(clearBind, m_shaders.canonicalProgram, true);
	if (m_boundVao != m_canonicalVao)
	{
		glBindVertexArray(m_canonicalVao);
		m_boundVao = m_canonicalVao;
	}
	uploadCanonicalData(quad.data(), sizeof(quad), nullptr, 0u);

	glEnable(GL_SCISSOR_TEST);
	if (clear.rectCount > 0u)
	{
		const uint32_t count = (std::min)(clear.rectCount, static_cast<uint32_t>(clear.rects.size()));
		for (uint32_t i = 0u; i < count; ++i)
		{
			const RHI::GfxRect &r = clear.rects[i];
			const uint32_t x0 = std::clamp(r.left, 0u, targetW);
			const uint32_t y0 = std::clamp(r.top, 0u, targetH);
			const uint32_t x1 = std::clamp(r.right, 0u, targetW);
			const uint32_t y1 = std::clamp(r.bottom, 0u, targetH);
			if (x1 <= x0 || y1 <= y0) continue;
			const GLint sy = bottomUpOrigin ? static_cast<GLint>(targetH - y1) : static_cast<GLint>(y0);
			glScissor(static_cast<GLint>(x0), sy, static_cast<GLsizei>(x1 - x0), static_cast<GLsizei>(y1 - y0));
			glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		}
	}
	else
	{
		const uint32_t x0 = std::clamp(viewport.x, 0u, targetW);
		const uint32_t y0 = std::clamp(viewport.y, 0u, targetH);
		const uint32_t x1 = std::clamp(viewport.x + viewport.width, 0u, targetW);
		const uint32_t y1 = std::clamp(viewport.y + viewport.height, 0u, targetH);
		if (x1 > x0 && y1 > y0)
		{
			const GLint sy = bottomUpOrigin ? static_cast<GLint>(targetH - y1) : static_cast<GLint>(y0);
			glScissor(static_cast<GLint>(x0), sy, static_cast<GLsizei>(x1 - x0), static_cast<GLsizei>(y1 - y0));
			glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		}
	}
	glDisable(GL_SCISSOR_TEST);
	applyViewport(viewport, targetH, bottomUpOrigin);
}

bool WebGLBackend::beginPass(
	const RHI::GfxRenderTargetBinding &target,
	const RHI::GfxViewport &viewport,
	const RHI::GfxClearParams &clear)
{
	if (!m_deviceReady || m_contextLost)
	{
		return false;
	}
	if (!m_contextCurrent)
	{
		emscripten_webgl_make_context_current(m_context);
		m_contextCurrent = true;
	}
	if (m_timerQuerySupported && !m_gpuTimerFrameOpen)
	{
		const GLuint q = m_gpuTimerQueries[m_gpuTimerWriteIdx];
		if (q != 0u && !m_gpuTimerActive[m_gpuTimerWriteIdx])
		{
			glBeginQuery(GL_TIME_ELAPSED_EXT, q);
			m_gpuTimerFrameOpen = true;
		}
	}

	const bool isOffscreen = (target.colorTexture != RHI::kInvalidTexture);
	bool targetChanged = !m_hasActiveTarget ||
		target.colorTexture != m_activeTarget.colorTexture ||
		target.colorMipLevel != m_activeTarget.colorMipLevel ||
		target.depthTexture != m_activeTarget.depthTexture ||
		target.depthMipLevel != m_activeTarget.depthMipLevel ||
		target.useDefaultDepth != m_activeTarget.useDefaultDepth;

	if (targetChanged)
	{
		if (isOffscreen)
		{
			const TextureResource *colorRes = findTexture(target.colorTexture);
			if (!colorRes || !colorRes->glTexture)
			{
				return false;
			}
			m_targetWidth = (std::max)(1u, colorRes->width >> target.colorMipLevel);
			m_targetHeight = (std::max)(1u, colorRes->height >> target.colorMipLevel);
			glBindFramebuffer(GL_FRAMEBUFFER, m_offscreenFbo);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
				colorRes->glTexture, static_cast<GLint>(target.colorMipLevel));

			bool depthBound = false;
			if (target.depthTexture != RHI::kInvalidTexture)
			{
				const TextureResource *depthRes = findTexture(target.depthTexture);
				if (depthRes && depthRes->glTexture)
				{
					const uint32_t dw = (std::max)(1u, depthRes->width >> target.depthMipLevel);
					const uint32_t dh = (std::max)(1u, depthRes->height >> target.depthMipLevel);
					if (dw >= m_targetWidth && dh >= m_targetHeight)
					{
						glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D,
							depthRes->glTexture, static_cast<GLint>(target.depthMipLevel));
						depthBound = true;
					}
				}
			}
			if (!depthBound)
			{
				if (target.useDefaultDepth)
				{
					const uint32_t rbo = getOrCreateDepthRenderbuffer(m_targetWidth, m_targetHeight);
					glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, rbo);
				}
				else
				{
					glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
				}
			}
			m_activeFbo = m_offscreenFbo;
			m_activeOffscreen = true;
		}
		else
		{
			m_targetWidth = m_swapchain.width;
			m_targetHeight = m_swapchain.height;
			m_activeFbo = m_msaaFbo;
			m_activeOffscreen = false;
			glBindFramebuffer(GL_FRAMEBUFFER, m_activeFbo);
		}
		m_activeTarget = target;
		m_hasActiveTarget = true;
	}

	const bool bottomUpOrigin = !m_activeOffscreen;
	applyViewport(viewport, m_targetHeight, bottomUpOrigin);

	if (clear.flags != RHI::GfxClear_None)
	{
		const bool isPartialRectClear = (clear.rectCount > 0u);
		const bool isSubViewportClear = !isPartialRectClear &&
			(viewport.x > 0u || viewport.y > 0u || viewport.width < m_targetWidth || viewport.height < m_targetHeight);
		if (isPartialRectClear || isSubViewportClear)
		{
			renderQuadClear(clear, viewport, m_targetWidth, m_targetHeight, bottomUpOrigin);
		}
		else
		{
			GLbitfield mask = 0u;
			if (clear.flags & RHI::GfxClear_Color)
			{
				glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
				glClearColor(clear.color[0], clear.color[1], clear.color[2], clear.color[3]);
				mask |= GL_COLOR_BUFFER_BIT;
			}
			if (clear.flags & RHI::GfxClear_Depth)
			{
				glDepthMask(GL_TRUE);
				glClearDepthf(clear.depth);
				mask |= GL_DEPTH_BUFFER_BIT;
			}
			if (clear.flags & RHI::GfxClear_Stencil)
			{
				glStencilMask(0xffu);
				glClearStencil(static_cast<GLint>(clear.stencil));
				mask |= GL_STENCIL_BUFFER_BIT;
			}
			if (mask)
			{
				glClear(mask);
				m_stateValid = false;
			}
		}
	}

	return true;
}

void WebGLBackend::endPass()
{
}

void WebGLBackend::setViewport(const RHI::GfxViewport &viewport)
{
	if (!m_deviceReady)
	{
		return;
	}
	applyViewport(viewport, m_targetHeight, !m_activeOffscreen);
}

bool WebGLBackend::drawVertices(
	const RHI::GfxPipelineState &pipeline,
	const RHI::GfxDrawBindings &bindings,
	const RHI::GfxCanonicalVertex *vertices,
	uint32_t vertexCount,
	const uint32_t *indices,
	uint32_t indexCount)
{
	if (!m_deviceReady || m_contextLost || !vertices || !vertexCount)
	{
		return false;
	}

	int32_t flipYLoc = -1;
	const uint32_t program = getOrCreateProgram(RHI::kInvalidVertexShader, bindings.pixelShader, false, flipYLoc);
	if (m_boundProgram != program)
	{
		glUseProgram(program);
		m_boundProgram = program;
	}
	const bool flipY = m_activeOffscreen;
	if (flipYLoc >= 0)
	{
		glUniform1f(flipYLoc, flipY ? -1.0f : 1.0f);
	}

	applyPipelineState(pipeline, flipY);
	applyDrawBindings(bindings, program);
	if (m_boundVao != m_canonicalVao)
	{
		glBindVertexArray(m_canonicalVao);
		m_boundVao = m_canonicalVao;
	}

	const size_t vertexBytes = static_cast<size_t>(vertexCount) * sizeof(RHI::GfxCanonicalVertex);
	const size_t indexBytes = (indices && indexCount) ? (static_cast<size_t>(indexCount) * sizeof(uint32_t)) : 0u;
	uploadCanonicalData(vertices, vertexBytes, indices, indexBytes);

	const GLenum mode = toGLTopology(pipeline.topology);
	if (indices && indexCount)
	{
		glDrawElements(mode, static_cast<GLsizei>(indexCount), GL_UNSIGNED_INT, nullptr);
	}
	else
	{
		glDrawArrays(mode, 0, static_cast<GLsizei>(vertexCount));
	}
	return true;
}

RHI::BufferHandle WebGLBackend::createBuffer(const RHI::GfxBufferDesc &desc)
{
	if (!m_deviceReady || !desc.sizeBytes)
	{
		return RHI::kInvalidBuffer;
	}
	GLuint buf = 0u;
	glGenBuffers(1, &buf);
	if (!buf)
	{
		return RHI::kInvalidBuffer;
	}
	const GLenum target = (desc.type == RHI::GfxBufferType::Index) ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER;
	const GLenum usage = (desc.usage == RHI::GfxBufferUsage::Dynamic) ? GL_STREAM_DRAW : GL_STATIC_DRAW;
	glBindBuffer(target, buf);
	glBufferData(target, static_cast<GLsizeiptr>(desc.sizeBytes), nullptr, usage);
	glBindBuffer(target, 0);

	if (m_bufferSlots.empty())
	{
		m_bufferSlots.emplace_back();
	}
	RHI::BufferHandle handle = RHI::kInvalidBuffer;
	if (!m_freeBufferSlots.empty())
	{
		handle = m_freeBufferSlots.back();
		m_freeBufferSlots.pop_back();
	}
	else
	{
		handle = static_cast<RHI::BufferHandle>(m_bufferSlots.size());
		m_bufferSlots.emplace_back();
	}
	m_bufferSlots[handle].alive = true;
	m_bufferSlots[handle].resource = BufferResource{ buf, desc, desc.sizeBytes };
	return handle;
}

void WebGLBackend::destroyBuffer(RHI::BufferHandle handle)
{
	BufferResource *res = findBuffer(handle);
	if (!res)
	{
		return;
	}
	if (res->glBuffer)
	{
		const uint32_t glBuf = res->glBuffer;
		if (m_boundArrayBuffer == glBuf) m_boundArrayBuffer = 0u;
		if (m_gpuVaoBoundIbo == glBuf) m_gpuVaoBoundIbo = 0u;
		for (auto &attr : m_gpuVaoAttribs)
		{
			if (attr.vbGl == glBuf) attr.valid = false;
		}
		glDeleteBuffers(1, &res->glBuffer);
	}
	*res = BufferResource{};
	m_bufferSlots[handle].alive = false;
	m_freeBufferSlots.push_back(handle);
}

bool WebGLBackend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	BufferResource *resPtr = findBuffer(handle);
	if (!resPtr || !resPtr->glBuffer || !data || !sizeBytes)
	{
		return false;
	}
	BufferResource &res = *resPtr;
	if (static_cast<size_t>(offsetBytes) + sizeBytes > res.desc.sizeBytes)
	{
		return false;
	}
	const bool isIndex = (res.desc.type == RHI::GfxBufferType::Index);
	const GLenum target = isIndex ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER;

	if (mode == RHI::GfxBufferUpdateMode::Discard &&
		res.desc.usage == RHI::GfxBufferUsage::Dynamic &&
		offsetBytes == 0u)
	{
		std::vector<ScratchPoolEntry> &pool = isIndex ? m_discardIboPool : m_discardVboPool;
		size_t &cursor = isIndex ? m_discardIboCursor : m_discardVboCursor;
		if (cursor >= pool.size())
		{
			GLuint newBuf = 0u;
			glGenBuffers(1, &newBuf);
			if (newBuf)
			{
				pool.push_back(ScratchPoolEntry{ newBuf, 0u });
			}
		}
		if (cursor < pool.size() && pool[cursor].glBuffer != 0u)
		{
			ScratchPoolEntry &entry = pool[cursor++];
			if (isIndex && m_boundVao != 0u)
			{
				glBindVertexArray(0);
				m_boundVao = 0u;
			}
			if (isIndex)
			{
				glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, entry.glBuffer);
			}
			else if (m_boundArrayBuffer != entry.glBuffer)
			{
				glBindBuffer(GL_ARRAY_BUFFER, entry.glBuffer);
				m_boundArrayBuffer = entry.glBuffer;
			}
			if (entry.capacity < sizeBytes)
			{
				size_t newCap = 4096u;
				while (newCap < sizeBytes) newCap *= 2u;
				glBufferData(target, static_cast<GLsizeiptr>(newCap), nullptr, GL_STREAM_DRAW);
				entry.capacity = newCap;
			}
			glBufferSubData(target, 0, static_cast<GLsizeiptr>(sizeBytes), data);
			res.usingScratch = true;
			res.scratchGlBuffer = entry.glBuffer;
			res.scratchOffset = 0u;
			return true;
		}
	}

	res.usingScratch = false;
	res.scratchGlBuffer = 0u;
	res.scratchOffset = 0u;
	if (target == GL_ELEMENT_ARRAY_BUFFER && m_boundVao != 0u)
	{
		glBindVertexArray(0);
		m_boundVao = 0u;
	}
	if (target == GL_ARRAY_BUFFER)
	{
		if (m_boundArrayBuffer != res.glBuffer)
		{
			glBindBuffer(GL_ARRAY_BUFFER, res.glBuffer);
			m_boundArrayBuffer = res.glBuffer;
		}
	}
	else
	{
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, res.glBuffer);
	}
	if (res.desc.usage == RHI::GfxBufferUsage::Dynamic &&
		offsetBytes == 0u &&
		(mode == RHI::GfxBufferUpdateMode::Discard || sizeBytes == res.desc.sizeBytes))
	{
		glBufferData(target, static_cast<GLsizeiptr>(sizeBytes), data, GL_STREAM_DRAW);
		res.allocatedBytes = sizeBytes;
	}
	else
	{
		if (res.allocatedBytes < static_cast<uint32_t>(offsetBytes) + sizeBytes ||
			(mode == RHI::GfxBufferUpdateMode::Discard && res.desc.usage == RHI::GfxBufferUsage::Dynamic))
		{
			glBufferData(target, static_cast<GLsizeiptr>(res.desc.sizeBytes), nullptr, GL_STREAM_DRAW);
			res.allocatedBytes = res.desc.sizeBytes;
		}
		glBufferSubData(target, static_cast<GLintptr>(offsetBytes), static_cast<GLsizeiptr>(sizeBytes), data);
	}
	return true;
}

bool WebGLBackend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw)
{
	if (!m_deviceReady || m_contextLost || draw.vertexBuffer == RHI::kInvalidBuffer)
	{
		return false;
	}
	const BufferResource *vbRes = findBuffer(draw.vertexBuffer);
	if (!vbRes || !vbRes->glBuffer)
	{
		return false;
	}

	const bool indexed = (draw.indexBuffer != RHI::kInvalidBuffer && draw.indexCount > 0u);
	GLuint ibGl = 0u;
	uint32_t ibScratchOffset = 0u;
	if (indexed)
	{
		const BufferResource *ibRes = findBuffer(draw.indexBuffer);
		if (!ibRes || !ibRes->glBuffer)
		{
			return false;
		}
		ibGl = ibRes->usingScratch ? ibRes->scratchGlBuffer : ibRes->glBuffer;
		ibScratchOffset = ibRes->usingScratch ? ibRes->scratchOffset : 0u;
	}

	const auto vsIt = (draw.vertexShader != RHI::kInvalidVertexShader)
		? m_vertexShaders.find(draw.vertexShader)
		: m_vertexShaders.end();
	const bool usingCustomVs = (vsIt != m_vertexShaders.end());

	int32_t flipYLoc = -1;
	if (!draw.vertexUniforms)
	{
		return false;
	}
	const uint32_t program = getOrCreateProgram(
		usingCustomVs ? draw.vertexShader : RHI::kInvalidVertexShader,
		draw.bindings.pixelShader,
		true,
		flipYLoc);
	if (m_boundProgram != program)
	{
		glUseProgram(program);
		m_boundProgram = program;
	}

	const bool flipY = m_activeOffscreen;
	applyPipelineState(draw.pipeline, flipY);
	applyDrawBindings(draw.bindings, program);

	if (usingCustomVs)
	{
		WebGLVsCustomConstantsBlock vsCustom;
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
		vsCustom.extraParams[0] = flipY ? -1.0f : 1.0f;
		vsCustom.extraParams[1] = static_cast<float>(m_targetWidth);
		vsCustom.extraParams[2] = static_cast<float>(m_targetHeight);
		if (!m_hasLastVsCustomBlock || std::memcmp(&vsCustom, &m_lastVsCustomBlock, sizeof(vsCustom)) != 0)
		{
			glBindBuffer(GL_UNIFORM_BUFFER, m_vsCustomUbo);
			glBufferData(GL_UNIFORM_BUFFER, sizeof(vsCustom), &vsCustom, GL_STREAM_DRAW);
			m_lastVsCustomBlock = vsCustom;
			m_hasLastVsCustomBlock = true;
		}
		m_hasLastVertexBlock = false;
	}
	else
	{
		const uint32_t fvfFlags = fvfFlagsFromLayout(draw.vertexLayout);
		const bool versionSkip = (m_hasLastVertexBlock &&
			draw.vertexUniforms->version != 0u &&
			draw.vertexUniforms->version == m_lastVertexUniformVersion &&
			fvfFlags == m_lastVertexFvfFlags &&
			flipY == m_lastVertexFlipY);
		if (!versionSkip)
		{
			const WebGLVertexUniformBlock vsBlock = packWebGLVertexUniformBlock(
				*draw.vertexUniforms,
				fvfFlags,
				flipY,
				static_cast<float>(m_targetWidth),
				static_cast<float>(m_targetHeight));
			if (!m_hasLastVertexBlock || std::memcmp(&vsBlock, &m_lastVertexBlock, sizeof(vsBlock)) != 0)
			{
				glBindBuffer(GL_UNIFORM_BUFFER, m_vsUbo);
				glBufferData(GL_UNIFORM_BUFFER, sizeof(vsBlock), &vsBlock, GL_STREAM_DRAW);
				m_lastVertexBlock = vsBlock;
				m_hasLastVertexBlock = true;
			}
			m_lastVertexUniformVersion = draw.vertexUniforms->version;
			m_lastVertexFvfFlags = fvfFlags;
			m_lastVertexFlipY = flipY;
		}
	}

	if (m_boundVao != m_gpuVao)
	{
		glBindVertexArray(m_gpuVao);
		m_boundVao = m_gpuVao;
	}
	const uint32_t vbGl = vbRes->usingScratch ? vbRes->scratchGlBuffer : vbRes->glBuffer;
	const uint32_t vbScratchOffset = vbRes->usingScratch ? vbRes->scratchOffset : 0u;

	// WebGL2 lacks glDrawElementsBaseVertex: fold baseVertex * stride directly into attribute byte offsets.
	const size_t stride = draw.vertexLayout.stride ? static_cast<size_t>(draw.vertexLayout.stride) : 16u;
	const size_t baseByteOffset = static_cast<size_t>(vbScratchOffset) + static_cast<size_t>(draw.vertexOffsetBytes) +
		(indexed && draw.baseVertex > 0 ? static_cast<size_t>(draw.baseVertex) * stride : 0u);

	auto bindAttrib = [&](uint32_t loc, GLint comps, GLenum type, GLboolean norm, size_t byteOffset)
	{
		if ((m_gpuVaoEnabledMask & (1u << loc)) == 0u)
		{
			glEnableVertexAttribArray(loc);
			m_gpuVaoEnabledMask |= static_cast<uint16_t>(1u << loc);
		}
		CachedGpuAttrib &cached = m_gpuVaoAttribs[loc];
		const uint8_t normByte = norm ? 1u : 0u;
		if (!cached.valid ||
			cached.vbGl != vbGl ||
			cached.comps != comps ||
			cached.type != static_cast<uint32_t>(type) ||
			cached.normalized != normByte ||
			cached.stride != static_cast<uint32_t>(stride) ||
			cached.byteOffset != byteOffset)
		{
			if (m_boundArrayBuffer != vbGl)
			{
				glBindBuffer(GL_ARRAY_BUFFER, vbGl);
				m_boundArrayBuffer = vbGl;
			}
			glVertexAttribPointer(loc, comps, type, norm, static_cast<GLsizei>(stride),
				reinterpret_cast<const void *>(byteOffset));
			cached = CachedGpuAttrib{ vbGl, comps, static_cast<uint32_t>(type), normByte, static_cast<uint32_t>(stride), byteOffset, true };
		}
	};

	uint16_t wantedMask = 0u;
	if (usingCustomVs)
	{
		for (const WebGLVsInputElement &el : vsIt->second.inputs)
		{
			if (el.semanticIndex >= 16u) continue;
			wantedMask |= static_cast<uint16_t>(1u << el.semanticIndex);
			GLint comps = 4;
			GLenum type = GL_FLOAT;
			GLboolean norm = GL_FALSE;
			switch (el.dataType)
			{
				case 0u: comps = 1; type = GL_FLOAT; break;
				case 1u: comps = 2; type = GL_FLOAT; break;
				case 2u: comps = 3; type = GL_FLOAT; break;
				case 3u: comps = 4; type = GL_FLOAT; break;
				case 4u: comps = 4; type = GL_UNSIGNED_BYTE; norm = GL_TRUE; break;
				case 5u: comps = 4; type = GL_UNSIGNED_BYTE; norm = GL_FALSE; break;
				case 6u: comps = 2; type = GL_SHORT; norm = GL_FALSE; break;
				case 7u: comps = 4; type = GL_SHORT; norm = GL_FALSE; break;
				default: break;
			}
			bindAttrib(el.semanticIndex, comps, type, norm, baseByteOffset + el.offset);
		}
	}
	else
	{
		for (uint32_t i = 0u; i < draw.vertexLayout.attributeCount; ++i)
		{
			const RHI::GfxVertexAttribute &attr = draw.vertexLayout.attributes[i];
			const uint32_t loc = attribLocationForSemantic(attr.semantic);
			if (loc >= 8u) continue;
			wantedMask |= static_cast<uint16_t>(1u << loc);
			GLint comps = 3;
			GLenum type = GL_FLOAT;
			GLboolean norm = GL_FALSE;
			switch (attr.format)
			{
				case RHI::GfxVertexAttrFormat::Float1:     comps = 1; type = GL_FLOAT; break;
				case RHI::GfxVertexAttrFormat::Float2:     comps = 2; type = GL_FLOAT; break;
				case RHI::GfxVertexAttrFormat::Float3:     comps = 3; type = GL_FLOAT; break;
				case RHI::GfxVertexAttrFormat::Float4:     comps = 4; type = GL_FLOAT; break;
				case RHI::GfxVertexAttrFormat::ColorBGRA8: comps = 4; type = GL_UNSIGNED_BYTE; norm = GL_TRUE; break;
				default: break;
			}
			bindAttrib(loc, comps, type, norm, baseByteOffset + attr.offset);
		}
	}

	uint16_t toDisable = static_cast<uint16_t>(m_gpuVaoEnabledMask & ~wantedMask);
	while (toDisable != 0u)
	{
		const uint32_t loc = static_cast<uint32_t>(__builtin_ctz(toDisable));
		toDisable &= static_cast<uint16_t>(toDisable - 1u);
		glDisableVertexAttribArray(loc);
		if (loc == 1u)
		{
			glVertexAttrib4f(1, 0.0f, 0.0f, 1.0f, 0.0f);
		}
		else if (loc == 2u)
		{
			glVertexAttrib4f(2, 1.0f, 1.0f, 1.0f, 1.0f);
		}
		else
		{
			glVertexAttrib4f(loc, 0.0f, 0.0f, 0.0f, 1.0f);
		}
		m_gpuVaoEnabledMask &= static_cast<uint16_t>(~(1u << loc));
	}

	const GLenum mode = toGLTopology(draw.pipeline.topology);
	if (indexed)
	{
		if (m_gpuVaoBoundIbo != ibGl)
		{
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibGl);
			m_gpuVaoBoundIbo = ibGl;
		}
		const GLenum idxType = (draw.indexFormat == RHI::GfxIndexFormat::UInt32) ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
		const size_t idxSize = (draw.indexFormat == RHI::GfxIndexFormat::UInt32) ? 4u : 2u;
		const uintptr_t idxOffset = static_cast<uintptr_t>(ibScratchOffset) + static_cast<uintptr_t>(draw.indexStart) * idxSize;
		glDrawElements(mode, static_cast<GLsizei>(draw.indexCount), idxType, reinterpret_cast<const void *>(idxOffset));
	}
	else
	{
		glDrawArrays(mode, 0, static_cast<GLsizei>(draw.vertexCount));
	}
	return true;
}

bool WebGLBackend::present()
{
	if (!m_deviceReady || m_contextLost)
	{
		return false;
	}
	if (!m_contextCurrent)
	{
		emscripten_webgl_make_context_current(m_context);
		m_contextCurrent = true;
	}
	if (m_msaaFbo)
	{
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_msaaFbo);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
		glBlitFramebuffer(
			0, 0, static_cast<GLint>(m_swapchain.width), static_cast<GLint>(m_swapchain.height),
			0, 0, static_cast<GLint>(m_swapchain.width), static_cast<GLint>(m_swapchain.height),
			GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_FRAMEBUFFER, m_msaaFbo);
	}
	m_discardVboCursor = 0u;
	m_discardIboCursor = 0u;
	if (m_timerQuerySupported)
	{
		if (m_gpuTimerFrameOpen)
		{
			glEndQuery(GL_TIME_ELAPSED_EXT);
			m_gpuTimerSeq[m_gpuTimerWriteIdx] = m_nextGpuTimerSeq++;
			m_gpuTimerActive[m_gpuTimerWriteIdx] = true;
			m_gpuTimerFrameOpen = false;
			m_gpuTimerWriteIdx = (m_gpuTimerWriteIdx + 1u) % kGpuTimerSlots;
		}
		GLint disjoint = 0;
		glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
		if (disjoint)
		{
			m_gpuTimerActive.fill(false);
			m_gpuTimerSeq.fill(0u);
		}
		else
		{
			uint64_t newestSeq = m_lastGpuFrameSeq;
			uint64_t newestNs = 0u;
			for (uint32_t i = 0u; i < kGpuTimerSlots; ++i)
			{
				if (!m_gpuTimerActive[i] || m_gpuTimerQueries[i] == 0u)
				{
					continue;
				}
				GLuint available = 0u;
				glGetQueryObjectuiv(m_gpuTimerQueries[i], GL_QUERY_RESULT_AVAILABLE, &available);
				if (available != 0u)
				{
					GLuint elapsedNs = 0u;
					glGetQueryObjectuiv(m_gpuTimerQueries[i], GL_QUERY_RESULT, &elapsedNs);
					if (elapsedNs > 0u && elapsedNs < 4000000000u && m_gpuTimerSeq[i] > newestSeq)
					{
						newestSeq = m_gpuTimerSeq[i];
						newestNs = static_cast<uint64_t>(elapsedNs);
					}
					m_gpuTimerActive[i] = false;
					m_gpuTimerSeq[i] = 0u;
				}
			}
			if (newestSeq > m_lastGpuFrameSeq && newestNs > 0u)
			{
				m_lastGpuFrameSeq = newestSeq;
				m_lastGpuFrameTimeNs = newestNs;
			}
		}
	}
	return true;
}

uint64_t WebGLBackend::queryLastGpuFrameTimeNs() const
{
	return m_lastGpuFrameTimeNs;
}

uint64_t WebGLBackend::queryLastGpuFrameSample(uint64_t *outSeq) const
{
	if (outSeq) *outSeq = m_lastGpuFrameSeq;
	return m_lastGpuFrameTimeNs;
}

#else

bool WebGLBackend::createSwapchainTargets(uint32_t, uint32_t, uint32_t) { return false; }
void WebGLBackend::releaseSwapchainTargets() {}
bool WebGLBackend::createDevice(const RHI::GfxSwapchainDesc &) { setError("WebGL2 requires Emscripten"); return false; }
void WebGLBackend::destroyDevice() {}
bool WebGLBackend::resetDevice(const RHI::GfxSwapchainDesc &) { return false; }
RHI::PixelShaderHandle WebGLBackend::createPixelShader(const uint32_t *, uint32_t) { return RHI::kInvalidPixelShader; }
void WebGLBackend::destroyPixelShader(RHI::PixelShaderHandle) {}
RHI::VertexShaderHandle WebGLBackend::createVertexShader(const uint32_t *, uint32_t, const uint32_t *, uint32_t) { return RHI::kInvalidVertexShader; }
void WebGLBackend::destroyVertexShader(RHI::VertexShaderHandle) {}
RHI::TextureHandle WebGLBackend::createTexture(const RHI::GfxTextureDesc &) { return RHI::kInvalidTexture; }
void WebGLBackend::destroyTexture(RHI::TextureHandle) {}
bool WebGLBackend::uploadTextureMip(RHI::TextureHandle, uint32_t, uint32_t, uint32_t, const uint8_t *, uint32_t, uint32_t) { return false; }
bool WebGLBackend::copyTexture(RHI::TextureHandle, uint32_t, const RHI::GfxRect *, RHI::TextureHandle, uint32_t, uint32_t, uint32_t) { return false; }
bool WebGLBackend::readbackTexture(RHI::TextureHandle, uint32_t, const RHI::GfxRect *, uint8_t *, uint32_t) { return false; }
void WebGLBackend::setGammaRamp(const uint16_t[256], const uint16_t[256], const uint16_t[256]) {}
uint32_t WebGLBackend::getOrCreateDepthRenderbuffer(uint32_t, uint32_t) { return 0u; }
uint32_t WebGLBackend::getOrCreateSampler(const RHI::GfxSamplerState &) { return 0u; }
uint32_t WebGLBackend::getOrCreateProgram(RHI::VertexShaderHandle, RHI::PixelShaderHandle, bool, int32_t &outFlipYLoc) { outFlipYLoc = -1; return 0u; }
void WebGLBackend::applyViewport(const RHI::GfxViewport &, uint32_t, bool) {}
void WebGLBackend::applyPipelineState(const RHI::GfxPipelineState &, bool) {}
void WebGLBackend::applyDrawBindings(const RHI::GfxDrawBindings &, uint32_t, bool) {}
void WebGLBackend::uploadCanonicalData(const void *, size_t, const void *, size_t) {}
void WebGLBackend::renderQuadClear(const RHI::GfxClearParams &, const RHI::GfxViewport &, uint32_t, uint32_t, bool) {}
bool WebGLBackend::beginPass(const RHI::GfxRenderTargetBinding &, const RHI::GfxViewport &, const RHI::GfxClearParams &) { return false; }
void WebGLBackend::endPass() {}
void WebGLBackend::setViewport(const RHI::GfxViewport &) {}
bool WebGLBackend::drawVertices(const RHI::GfxPipelineState &, const RHI::GfxDrawBindings &, const RHI::GfxCanonicalVertex *, uint32_t, const uint32_t *, uint32_t) { return false; }
RHI::BufferHandle WebGLBackend::createBuffer(const RHI::GfxBufferDesc &) { return RHI::kInvalidBuffer; }
void WebGLBackend::destroyBuffer(RHI::BufferHandle) {}
bool WebGLBackend::updateBuffer(RHI::BufferHandle, uint32_t, const void *, uint32_t, RHI::GfxBufferUpdateMode) { return false; }
bool WebGLBackend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &) { return false; }
bool WebGLBackend::present() { return false; }
uint64_t WebGLBackend::queryLastGpuFrameTimeNs() const { return 0u; }
uint64_t WebGLBackend::queryLastGpuFrameSample(uint64_t *outSeq) const { if (outSeq) *outSeq = 0u; return 0u; }

#endif

} // namespace WebGL
} // namespace Graphics
} // namespace GeneralsX
