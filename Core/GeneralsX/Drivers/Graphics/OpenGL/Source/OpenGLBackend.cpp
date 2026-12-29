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
#include <atomic>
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

inline constexpr size_t kVertexUboRingBytes       = 4u * 1024u * 1024u;
inline constexpr size_t kCombinerUboRingBytes     = 2u * 1024u * 1024u;
inline constexpr size_t kVsCustomUboRingBytes     = 2u * 1024u * 1024u;
inline constexpr size_t kPsConstUboRingBytes      = 1u * 1024u * 1024u;
inline constexpr size_t kInitialCanonicalVerts    = 32768u;
inline constexpr size_t kInitialCanonicalIndices  = 131072u;

std::atomic<OpenGLBackend *> g_activeOpenGLBackend{ nullptr };
bool g_hasProbedCapabilities = false;
GLCapabilities g_probedCapabilities;

uint32_t floatToBits(float f)
{
	uint32_t bits = 0u;
	std::memcpy(&bits, &f, sizeof(bits));
	return bits;
}

bool vertexLayoutsEqual(const RHI::GfxVertexLayout &a, const RHI::GfxVertexLayout &b)
{
	if (a.fvfKey != b.fvfKey ||
		a.stride != b.stride ||
		a.preTransformed != b.preTransformed ||
		a.attributeCount != b.attributeCount)
	{
		return false;
	}
	for (uint32_t i = 0u; i < a.attributeCount; ++i)
	{
		if (a.attributes[i].semantic != b.attributes[i].semantic ||
			a.attributes[i].format != b.attributes[i].format ||
			a.attributes[i].offset != b.attributes[i].offset)
		{
			return false;
		}
	}
	return true;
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

GLenum toGLBlendFactorRgb(RHI::GfxBlendFactor factor)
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

GLenum toGLBlendFactorAlpha(RHI::GfxBlendFactor factor)
{
	switch (factor)
	{
		case RHI::GfxBlendFactor::Zero:        return kGL_ZERO;
		case RHI::GfxBlendFactor::One:         return kGL_ONE;
		case RHI::GfxBlendFactor::SrcColor:
		case RHI::GfxBlendFactor::SrcAlpha:    return kGL_SRC_ALPHA;
		case RHI::GfxBlendFactor::InvSrcColor:
		case RHI::GfxBlendFactor::InvSrcAlpha: return kGL_ONE_MINUS_SRC_ALPHA;
		case RHI::GfxBlendFactor::DstColor:
		case RHI::GfxBlendFactor::DstAlpha:    return kGL_DST_ALPHA;
		case RHI::GfxBlendFactor::InvDstColor:
		case RHI::GfxBlendFactor::InvDstAlpha: return kGL_ONE_MINUS_DST_ALPHA;
		default:                               return kGL_ONE;
	}
}

GLenum toGLBlendOp(RHI::GfxBlendOp op)
{
	switch (op)
	{
		case RHI::GfxBlendOp::Subtract:    return kGL_FUNC_SUBTRACT;
		case RHI::GfxBlendOp::RevSubtract: return kGL_FUNC_REVERSE_SUBTRACT;
		case RHI::GfxBlendOp::Min:         return kGL_MIN;
		case RHI::GfxBlendOp::Max:         return kGL_MAX;
		case RHI::GfxBlendOp::Add:
		default:                           return kGL_FUNC_ADD;
	}
}

GLenum toGLFillMode(RHI::GfxFillMode mode)
{
	switch (mode)
	{
		case RHI::GfxFillMode::Point:     return kGL_POINT;
		case RHI::GfxFillMode::Wireframe: return kGL_LINE;
		case RHI::GfxFillMode::Solid:
		default:                          return kGL_FILL;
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
		case RHI::GfxAddressMode::Border: return static_cast<GLint>(kGL_CLAMP_TO_BORDER);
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
		const RHI::GfxVertexAttribute &attr = layout.attributes[i];
		switch (attr.semantic)
		{
			case RHI::GfxVertexAttrSemantic::Normal:    flags |= kGLFvfFlag_HasNormal; break;
			case RHI::GfxVertexAttrSemantic::Diffuse:   flags |= kGLFvfFlag_HasDiffuse; break;
			case RHI::GfxVertexAttrSemantic::Specular:  flags |= kGLFvfFlag_HasSpecular; break;
			case RHI::GfxVertexAttrSemantic::TexCoord0:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kGLFvfFlag_Tex0Is2D;
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord1:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kGLFvfFlag_Tex1Is2D;
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord2:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kGLFvfFlag_Tex2Is2D;
				break;
			case RHI::GfxVertexAttrSemantic::TexCoord3:
				if (attr.format == RHI::GfxVertexAttrFormat::Float2) flags |= kGLFvfFlag_Tex3Is2D;
				break;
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

uint64_t makeDepthKey(uint32_t width, uint32_t height)
{
	return (static_cast<uint64_t>(width) << 32) | static_cast<uint64_t>(height);
}

uint64_t makeProgramKey(RHI::VertexShaderHandle vsHandle, RHI::PixelShaderHandle psHandle)
{
	return (static_cast<uint64_t>(vsHandle) << 32) | static_cast<uint64_t>(psHandle);
}

void applyAdapterCapabilitiesToInfo(const GLCapabilities &caps, RHI::GfxAdapterInfo &info)
{
	info.driverName = "OpenGL 3.3";
	if (!caps.renderer.empty())
	{
		info.description = caps.renderer;
	}
	info.maxTextureSize = static_cast<uint32_t>((std::max)(1024, caps.maxTextureSize));
	info.maxAnisotropy = static_cast<uint32_t>((std::max)(1.0f, caps.maxAnisotropy));
	info.availableTextureMem = static_cast<uint32_t>((std::min)(caps.availableTextureMemBytes, static_cast<uint64_t>(0xFFFFFFFFu)));
	info.supportsBCCompression = caps.hasS3TC;
	info.supportsMSAA4x = (caps.maxSamples >= 4);
	info.supportsGpuFixedFunction = true;
	info.supportsZBias = true;
	info.supportsBlendOp = true;
	info.supportsBorderAddress = true;
	info.supportsGammaRamp = true;
	info.supportsDot3 = true;
	info.supportsSpecular = true;
	info.supportsBgraTextures = true;
	info.supportsBumpEnvMap = true;
}

} // namespace

bool probeOpenGLSupport(char *reasonBuffer, size_t reasonSize)
{
#ifdef SAGE_USE_SDL3
	auto setReason = [&](const char *msg) {
		if (reasonBuffer && reasonSize > 0u)
		{
			std::snprintf(reasonBuffer, reasonSize, "%s", msg ? msg : "unknown OpenGL error");
		}
	};

	if (g_hasProbedCapabilities)
	{
		return true;
	}

	SDL_Window *prevWindow = SDL_GL_GetCurrentWindow();
	SDL_GLContext prevContext = SDL_GL_GetCurrentContext();

	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

	SDL_Window *probeWindow = SDL_CreateWindow(
		"GeneralsX OpenGL Probe",
		64,
		64,
		SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
	if (!probeWindow)
	{
		setReason(SDL_GetError());
		return false;
	}

	SDL_GLContext probeCtx = SDL_GL_CreateContext(probeWindow);
	if (!probeCtx)
	{
		setReason(SDL_GetError());
		SDL_DestroyWindow(probeWindow);
		return false;
	}

	if (!SDL_GL_MakeCurrent(probeWindow, probeCtx))
	{
		setReason(SDL_GetError());
		SDL_GL_DestroyContext(probeCtx);
		SDL_DestroyWindow(probeWindow);
		return false;
	}

	GLFunctionTable gl;
	std::string err;
	bool ok = loadGLFunctions(gl, err);
	GLCapabilities caps;
	if (ok)
	{
		caps = queryGLCapabilities(gl);
		if (!isGLVersionAtLeast(caps.majorVersion, caps.minorVersion, 3, 3))
		{
			char msg[160] = {};
			std::snprintf(msg, sizeof(msg), "OpenGL 3.3 Core required, found %d.%d (%s)",
				caps.majorVersion, caps.minorVersion, caps.version.c_str());
			err = msg;
			ok = false;
		}
	}

	if (ok)
	{
		g_probedCapabilities = caps;
		g_hasProbedCapabilities = true;
	}
	else
	{
		setReason(err.c_str());
	}

	if (prevWindow && prevContext)
	{
		SDL_GL_MakeCurrent(prevWindow, prevContext);
	}
	else
	{
		SDL_GL_MakeCurrent(probeWindow, nullptr);
	}
	SDL_GL_DestroyContext(probeCtx);
	SDL_DestroyWindow(probeWindow);
	return ok;
#else
	if (reasonBuffer && reasonSize > 0u)
	{
		std::snprintf(reasonBuffer, reasonSize, "OpenGL driver requires SAGE_USE_SDL3=ON");
	}
	return false;
#endif
}

OpenGLBackend::OpenGLBackend(std::string *externalErrorSink)
	: m_externalErrorSink(externalErrorSink)
{
	g_activeOpenGLBackend.store(this, std::memory_order_release);
}

OpenGLBackend::~OpenGLBackend()
{
	destroyDevice();
	OpenGLBackend *expected = this;
	g_activeOpenGLBackend.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

void OpenGLBackend::setLastError(const std::string &err)
{
	m_lastError = err;
	if (m_externalErrorSink)
	{
		*m_externalErrorSink = err;
	}
}

bool OpenGLBackend::canSubmitFrameActive()
{
	OpenGLBackend *active = g_activeOpenGLBackend.load(std::memory_order_acquire);
	return active ? active->canSubmitFrame() : true;
}

bool OpenGLBackend::canSubmitFrame() const
{
#ifdef SAGE_USE_SDL3
	if (!m_deviceReady || !m_window)
	{
		return false;
	}
	const SDL_WindowFlags flags = SDL_GetWindowFlags(m_window);
	// GeneralsX @bugfix Mr. Meeseeks 18/12/2026 External host windows do not pump SDL resize/minimize events, so validate m_swapchain dimensions instead.
	if ((flags & SDL_WINDOW_EXTERNAL) != 0)
	{
		return m_swapchain.width > 0u && m_swapchain.height > 0u;
	}
	if ((flags & SDL_WINDOW_MINIMIZED) != 0)
	{
		return false;
	}
	int pixW = 0;
	int pixH = 0;
	SDL_GetWindowSizeInPixels(m_window, &pixW, &pixH);
	if (pixW <= 0 || pixH <= 0)
	{
		return false;
	}
#endif
	return true;
}

bool OpenGLBackend::ensureCurrentContext() const
{
#ifdef SAGE_USE_SDL3
	if (m_window && m_context && SDL_GL_GetCurrentContext() != m_context)
	{
		return SDL_GL_MakeCurrent(m_window, m_context);
	}
#endif
	return m_context != nullptr;
}

bool OpenGLBackend::initializeAdapter()
{
	if (!g_hasProbedCapabilities)
	{
		char reason[256] = {};
		probeOpenGLSupport(reason, sizeof(reason));
	}

	m_cachedAdapterInfo = {};
	m_cachedAdapterInfo.driverName = "OpenGL 3.3";
	m_cachedAdapterInfo.description = "OpenGL 3.3 Core";
	m_cachedAdapterInfo.vendorId = 0;
	m_cachedAdapterInfo.deviceId = 0;
	m_cachedAdapterInfo.whqlLevel = 1;
	m_cachedAdapterInfo.maxTextureSize = 4096;
	m_cachedAdapterInfo.maxAnisotropy = 16;
	m_cachedAdapterInfo.availableTextureMem = 512u * 1024u * 1024u;
	m_cachedAdapterInfo.supportsBCCompression = false;
	m_cachedAdapterInfo.supportsMSAA4x = false;
	m_cachedAdapterInfo.supportsGpuFixedFunction = true;
	m_cachedAdapterInfo.supportsZBias = true;
	m_cachedAdapterInfo.supportsBlendOp = true;
	m_cachedAdapterInfo.supportsBorderAddress = true;
	m_cachedAdapterInfo.supportsGammaRamp = true;
	m_cachedAdapterInfo.supportsDot3 = true;
	m_cachedAdapterInfo.supportsSpecular = true;
	m_cachedAdapterInfo.supportsBgraTextures = true;
	m_cachedAdapterInfo.supportsBumpEnvMap = true;
	m_cachedAdapterInfo.defaultDisplayMode = { 1024u, 768u, 60u };

	if (g_hasProbedCapabilities)
	{
		applyAdapterCapabilitiesToInfo(g_probedCapabilities, m_cachedAdapterInfo);
	}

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
				m_cachedAdapterInfo.defaultDisplayMode = {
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
			auto addMode = [this](uint32_t w, uint32_t h, uint32_t hz) {
				if (w < 800u || h < 600u)
				{
					return;
				}
				const bool duplicate = std::any_of(
					m_cachedAdapterInfo.displayModes.begin(),
					m_cachedAdapterInfo.displayModes.end(),
					[w, h, hz](const RHI::GfxDisplayMode &existing) {
						return existing.width == w && existing.height == h && existing.refreshRate == hz;
					});
				if (!duplicate)
				{
					m_cachedAdapterInfo.displayModes.push_back({ w, h, hz });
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
	if (!m_swapchain.width) m_swapchain.width = 1024u;
	if (!m_swapchain.height) m_swapchain.height = 768u;

#ifdef SAGE_USE_SDL3
	m_window = static_cast<SDL_Window *>(GeneralsX::Graphics::getSDLWindow());
	if (!m_window && desc.nativeWindow)
	{
		m_window = static_cast<SDL_Window *>(desc.nativeWindow);
	}
	if (!m_window)
	{
		setLastError("No active SDL_Window available for OpenGL context creation");
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		return false;
	}

	m_context = SDL_GL_CreateContext(m_window);
	if (!m_context)
	{
		setLastError(std::string("SDL_GL_CreateContext failed: ") + SDL_GetError());
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		return false;
	}
	if (!SDL_GL_MakeCurrent(m_window, m_context))
	{
		setLastError(std::string("SDL_GL_MakeCurrent failed: ") + SDL_GetError());
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		SDL_GL_DestroyContext(m_context);
		m_context = nullptr;
		return false;
	}
	SDL_GL_SetSwapInterval(desc.presentInterval != 0u ? static_cast<int>(desc.presentInterval) : 0);

	std::string loadErr;
	if (!loadGLFunctions(m_gl, loadErr))
	{
		setLastError(loadErr);
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		destroyDevice();
		return false;
	}

	m_caps = queryGLCapabilities(m_gl);
	g_probedCapabilities = m_caps;
	g_hasProbedCapabilities = true;
	if (!isGLVersionAtLeast(m_caps.majorVersion, m_caps.minorVersion, 3, 3))
	{
		char buf[128] = "";
		std::snprintf(buf, sizeof(buf), "OpenGL 3.3 Core required, got %d.%d (%s)",
			m_caps.majorVersion, m_caps.minorVersion, m_caps.version.c_str());
		setLastError(buf);
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		destroyDevice();
		return false;
	}

	applyAdapterCapabilitiesToInfo(m_caps, m_cachedAdapterInfo);

	std::string shaderErr;
	if (!createGLShaderPrograms(m_gl, m_shaders, shaderErr))
	{
		setLastError(shaderErr);
		fprintf(stderr, "ERROR: OpenGLBackend - %s\n", m_lastError.c_str());
		destroyDevice();
		return false;
	}

	m_gl.Enable(kGL_PROGRAM_POINT_SIZE);

	m_gl.GenVertexArrays(1, &m_canonicalVAO);
	m_gl.GenBuffers(1, &m_canonicalVBO);
	m_gl.GenBuffers(1, &m_canonicalIBO);
	m_gl.GenBuffers(1, &m_instanceVBO);
	m_gl.GenVertexArrays(1, &m_ffpVAO);
	m_gl.GenVertexArrays(1, &m_ffpInstancedVAO);
	m_gl.GenVertexArrays(1, &m_ffpBillboardVAO);
	m_gl.GenVertexArrays(1, &m_customVsVAO);
	m_gl.GenBuffers(1, &m_vertexUBO);
	m_gl.GenBuffers(1, &m_combinerUBO);
	m_gl.GenBuffers(1, &m_vsCustomUBO);
	m_gl.GenBuffers(1, &m_psConstUBO);

	m_uboAlignment = static_cast<size_t>((std::max)(16, m_caps.uniformBufferOffsetAlignment));
	m_canonicalVBOSize = kInitialCanonicalVerts * sizeof(RHI::GfxCanonicalVertex);
	m_canonicalIBOSize = kInitialCanonicalIndices * sizeof(uint32_t);
	m_instanceVBOSize = 1024u * 1024u;
	// GeneralsX @performance Mr. Meeseeks 26/12/2026 Gate rigid and billboard instancing capabilities on optional shader program availability.
	m_cachedAdapterInfo.supportsGpuInstancing =
		(m_shaders.ffpInstancedProgram != 0u && m_gl.VertexAttribDivisor != nullptr && m_gl.DrawElementsInstancedBaseVertex != nullptr);
	m_cachedAdapterInfo.supportsGpuBillboardInstancing =
		(m_shaders.ffpBillboardProgram != 0u && m_gl.VertexAttribDivisor != nullptr && m_gl.DrawArraysInstanced != nullptr);
	allocateStreamingRings();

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
	m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, m_canonicalIBO);
	m_gl.BindVertexArray(0);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, 0);

	m_gl.GenTextures(1, &m_whiteTexture);
	m_gl.BindTexture(kGL_TEXTURE_2D, m_whiteTexture);
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_BASE_LEVEL, 0);
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MAX_LEVEL, 0);
	const uint8_t white[4] = { 255, 255, 255, 255 };
	m_gl.PixelStorei(kGL_UNPACK_ALIGNMENT, 1);
	m_gl.TexImage2D(kGL_TEXTURE_2D, 0, static_cast<GLint>(kGL_RGBA8), 1, 1, 0, kGL_RGBA, kGL_UNSIGNED_BYTE, white);

	m_gl.GenTextures(1, &m_gammaTexture);
	m_gl.BindTexture(kGL_TEXTURE_2D, m_gammaTexture);
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_BASE_LEVEL, 0);
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MAX_LEVEL, 0);
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MIN_FILTER, static_cast<GLint>(kGL_LINEAR));
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_MAG_FILTER, static_cast<GLint>(kGL_LINEAR));
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_WRAP_S, static_cast<GLint>(kGL_CLAMP_TO_EDGE));
	m_gl.TexParameteri(kGL_TEXTURE_2D, kGL_TEXTURE_WRAP_T, static_cast<GLint>(kGL_CLAMP_TO_EDGE));
	std::array<uint8_t, 256u * 4u> identityLut = {};
	for (uint32_t i = 0u; i < 256u; ++i)
	{
		identityLut[i * 4u + 0u] = static_cast<uint8_t>(i);
		identityLut[i * 4u + 1u] = static_cast<uint8_t>(i);
		identityLut[i * 4u + 2u] = static_cast<uint8_t>(i);
		identityLut[i * 4u + 3u] = 255u;
	}
	m_gl.TexImage2D(kGL_TEXTURE_2D, 0, static_cast<GLint>(kGL_RGBA8), 256, 1, 0, kGL_RGBA, kGL_UNSIGNED_BYTE, identityLut.data());
	m_gl.BindTexture(kGL_TEXTURE_2D, 0);
	m_gammaEnabled = false;

	m_gl.GenFramebuffers(1, &m_offscreenFBO);
	m_gl.GenFramebuffers(1, &m_readbackFBO);
	m_defaultSampler = getOrCreateSampler(RHI::GfxSamplerState{});

	m_activeOffscreen = false;
	m_passInitialized = false;
	m_boundColorTarget = RHI::kInvalidTexture;
	m_boundDepthTarget = RHI::kInvalidTexture;
	m_boundUseDefaultDepth = false;
	m_viewportValid = false;
	m_targetWidth = m_swapchain.width;
	m_targetHeight = m_swapchain.height;
	refreshFramebufferPixelSize();
	resetStateCache();
	m_currentViewport = { 0u, 0u, m_targetWidth, m_targetHeight, 0.0f, 1.0f };
	m_deviceReady = true;

	fprintf(stderr, "INFO: OpenGL 3.3 Core backend initialized (Renderer: %s, Version: %s, S3TC: %s, MSAA4x: %s, PersistentRings: %s)\n",
		m_caps.renderer.c_str(),
		m_caps.version.c_str(),
		m_caps.hasS3TC ? "yes" : "no",
		(m_caps.maxSamples >= 4) ? "yes" : "no",
		m_usePersistentRings ? "yes" : "no");
	return true;
#else
	setLastError("OpenGLBackend requires SAGE_USE_SDL3=ON");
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

	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Tear down optional GPU timer query ring
	if (m_gpuTimerFrameOpen && m_gl.EndQuery)
	{
		m_gl.EndQuery(kGL_TIME_ELAPSED);
		m_gpuTimerFrameOpen = false;
	}
	if (m_gl.DeleteQueries)
	{
		for (uint32_t i = 0u; i < kGpuTimerSlots; ++i)
		{
			if (m_gpuTimerQueries[i] != 0u)
			{
				m_gl.DeleteQueries(1, &m_gpuTimerQueries[i]);
				m_gpuTimerQueries[i] = 0u;
			}
			m_gpuTimerSeq[i] = 0u;
			m_gpuTimerActive[i] = false;
		}
	}
	m_gpuTimerWriteIdx = 0u;
	m_nextGpuTimerSeq = 1u;
	m_lastGpuFrameTimeNs = 0u;
	m_lastGpuFrameSeq = 0u;

	for (GLTextureSlot &slot : m_textureSlots)
	{
		if (slot.alive && slot.res.id && m_gl.DeleteTextures)
		{
			m_gl.DeleteTextures(1, &slot.res.id);
		}
	}
	m_textureSlots.clear();
	m_freeTextureHandles.clear();

	for (GLBufferSlot &slot : m_bufferSlots)
	{
		if (slot.alive && slot.res.id && m_gl.DeleteBuffers)
		{
			m_gl.DeleteBuffers(1, &slot.res.id);
		}
	}
	m_bufferSlots.clear();
	m_freeBufferHandles.clear();

	for (const auto &[handle, ps] : m_pixelShaders)
	{
		(void)handle;
		if (ps.fragShader && m_gl.DeleteShader) m_gl.DeleteShader(ps.fragShader);
	}
	m_pixelShaders.clear();

	for (const auto &[handle, vs] : m_vertexShaders)
	{
		(void)handle;
		if (vs.vertShader && m_gl.DeleteShader) m_gl.DeleteShader(vs.vertShader);
	}
	m_vertexShaders.clear();

	for (const auto &[key, entry] : m_customPrograms)
	{
		(void)key;
		if (entry.program && m_gl.DeleteProgram) m_gl.DeleteProgram(entry.program);
	}
	m_customPrograms.clear();

	for (const auto &[key, samp] : m_samplers)
	{
		(void)key;
		if (samp && m_gl.DeleteSamplers) m_gl.DeleteSamplers(1, &samp);
	}
	m_samplers.clear();
	m_defaultSampler = 0u;

	for (const auto &[key, rbo] : m_offscreenDepthRBOs)
	{
		(void)key;
		if (rbo && m_gl.DeleteRenderbuffers) m_gl.DeleteRenderbuffers(1, &rbo);
	}
	m_offscreenDepthRBOs.clear();
	m_validatedOffscreenFboKeys.clear();

	releasePersistentRingMappings();

	if (m_msaaColorRBO && m_gl.DeleteRenderbuffers)
	{
		m_gl.DeleteRenderbuffers(1, &m_msaaColorRBO);
		m_msaaColorRBO = 0;
	}
	if (m_msaaDepthRBO && m_gl.DeleteRenderbuffers)
	{
		m_gl.DeleteRenderbuffers(1, &m_msaaDepthRBO);
		m_msaaDepthRBO = 0;
	}
	if (m_msaaFBO && m_gl.DeleteFramebuffers)
	{
		m_gl.DeleteFramebuffers(1, &m_msaaFBO);
		m_msaaFBO = 0;
	}
	m_msaaWidth = 0u;
	m_msaaHeight = 0u;
	m_msaaSamples = 0u;
	m_msaaDirty = false;

	if (m_offscreenFBO && m_gl.DeleteFramebuffers)
	{
		m_gl.DeleteFramebuffers(1, &m_offscreenFBO);
		m_offscreenFBO = 0;
	}
	if (m_readbackFBO && m_gl.DeleteFramebuffers)
	{
		m_gl.DeleteFramebuffers(1, &m_readbackFBO);
		m_readbackFBO = 0;
	}
	if (m_whiteTexture && m_gl.DeleteTextures)
	{
		m_gl.DeleteTextures(1, &m_whiteTexture);
		m_whiteTexture = 0;
	}
	if (m_gammaTexture && m_gl.DeleteTextures)
	{
		m_gl.DeleteTextures(1, &m_gammaTexture);
		m_gammaTexture = 0;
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
	if (m_vsCustomUBO && m_gl.DeleteBuffers)
	{
		m_gl.DeleteBuffers(1, &m_vsCustomUBO);
		m_vsCustomUBO = 0;
	}
	if (m_psConstUBO && m_gl.DeleteBuffers)
	{
		m_gl.DeleteBuffers(1, &m_psConstUBO);
		m_psConstUBO = 0;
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
	if (m_instanceVBO && m_gl.DeleteBuffers)
	{
		m_gl.DeleteBuffers(1, &m_instanceVBO);
		m_instanceVBO = 0;
	}
	m_canonicalVBOSize = 0;
	m_canonicalIBOSize = 0;
	m_instanceVBOSize = 0;
	m_canonicalVertexCursor = 0;
	m_canonicalIndexCursor = 0;
	m_instanceCursor = 0;
	m_vertexUboOffset = 0;
	m_combinerUboOffset = 0;
	m_vsCustomUboOffset = 0;
	m_psConstUboOffset = 0;
	m_passInitialized = false;
	m_boundColorTarget = RHI::kInvalidTexture;
	m_boundDepthTarget = RHI::kInvalidTexture;
	m_boundUseDefaultDepth = false;
	m_viewportValid = false;
	m_cachedFbWidth = 0;
	m_cachedFbHeight = 0;
	m_fbSizeRefreshedThisFrame = false;
	resetStateCache();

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
	if (m_ffpInstancedVAO && m_gl.DeleteVertexArrays)
	{
		m_gl.DeleteVertexArrays(1, &m_ffpInstancedVAO);
		m_ffpInstancedVAO = 0;
	}
	if (m_ffpBillboardVAO && m_gl.DeleteVertexArrays)
	{
		m_gl.DeleteVertexArrays(1, &m_ffpBillboardVAO);
		m_ffpBillboardVAO = 0;
	}
	if (m_customVsVAO && m_gl.DeleteVertexArrays)
	{
		m_gl.DeleteVertexArrays(1, &m_customVsVAO);
		m_customVsVAO = 0;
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
	ensureCurrentContext();
#ifdef SAGE_USE_SDL3
	SDL_GL_SetSwapInterval(desc.presentInterval != 0u ? static_cast<int>(desc.presentInterval) : 0);
#endif
	m_swapchain = desc;
	if (!m_swapchain.width) m_swapchain.width = 1024u;
	if (!m_swapchain.height) m_swapchain.height = 768u;
	m_activeOffscreen = false;
	m_passInitialized = false;
	m_boundColorTarget = RHI::kInvalidTexture;
	m_boundDepthTarget = RHI::kInvalidTexture;
	m_boundUseDefaultDepth = false;
	m_viewportValid = false;
	m_msaaDirty = false;
	m_targetWidth = m_swapchain.width;
	m_targetHeight = m_swapchain.height;
	m_currentViewport = { 0u, 0u, m_targetWidth, m_targetHeight, 0.0f, 1.0f };
	refreshFramebufferPixelSize();
	resetStateCache();
	m_gl.BindFramebuffer(kGL_FRAMEBUFFER, 0);
	applyViewport(m_currentViewport);
	return true;
}

RHI::PixelShaderHandle OpenGLBackend::createPixelShader(const uint32_t *bytecode, uint32_t dwordCount)
{
	if (!m_deviceReady || !bytecode || !dwordCount)
	{
		return RHI::kInvalidPixelShader;
	}
	ensureCurrentContext();

	std::string glsl;
	std::string err;
	if (!translateD3D8PixelShaderToGlsl(bytecode, dwordCount, glsl, &err))
	{
		fprintf(stderr, "WARNING: OpenGLBackend::createPixelShader translation failed: %s\n", err.c_str());
		return RHI::kInvalidPixelShader;
	}

	GLuint frag = compileGLShaderStage(m_gl, kGL_FRAGMENT_SHADER, glsl.c_str(), "CustomPS", err);
	if (!frag)
	{
		fprintf(stderr, "WARNING: OpenGLBackend::createPixelShader GLSL compile failed: %s\n", err.c_str());
		return RHI::kInvalidPixelShader;
	}

	const RHI::PixelShaderHandle handle = m_nextPixelShaderHandle++;
	m_pixelShaders.emplace(handle, GLCustomPixelShader{ frag });
	return handle;
}

void OpenGLBackend::destroyPixelShader(RHI::PixelShaderHandle handle)
{
	const auto it = m_pixelShaders.find(handle);
	if (it == m_pixelShaders.end())
	{
		return;
	}
	ensureCurrentContext();
	for (auto progIt = m_customPrograms.begin(); progIt != m_customPrograms.end();)
	{
		const RHI::PixelShaderHandle progPs = static_cast<RHI::PixelShaderHandle>(progIt->first & 0xFFFFFFFFull);
		if (progPs == handle)
		{
			if (m_boundProgram == progIt->second.program)
			{
				m_boundProgram = 0u;
				m_gl.UseProgram(0);
			}
			m_gl.DeleteProgram(progIt->second.program);
			progIt = m_customPrograms.erase(progIt);
		}
		else
		{
			++progIt;
		}
	}
	if (it->second.fragShader)
	{
		m_gl.DeleteShader(it->second.fragShader);
	}
	m_pixelShaders.erase(it);
}

RHI::VertexShaderHandle OpenGLBackend::createVertexShader(
	const uint32_t *declaration,
	uint32_t declDwordCount,
	const uint32_t *function,
	uint32_t funcDwordCount)
{
	if (!m_deviceReady || !declaration || !function || !declDwordCount || !funcDwordCount)
	{
		return RHI::kInvalidVertexShader;
	}
	ensureCurrentContext();

	std::string glsl;
	std::vector<GLVsInputElement> inputs;
	std::string err;
	if (!translateD3D8VertexShaderToGlsl(declaration, declDwordCount, function, funcDwordCount, glsl, inputs, &err))
	{
		fprintf(stderr, "WARNING: OpenGLBackend::createVertexShader translation failed: %s\n", err.c_str());
		return RHI::kInvalidVertexShader;
	}

	GLuint vert = compileGLShaderStage(m_gl, kGL_VERTEX_SHADER, glsl.c_str(), "CustomVS", err);
	if (!vert)
	{
		fprintf(stderr, "WARNING: OpenGLBackend::createVertexShader GLSL compile failed: %s\n", err.c_str());
		return RHI::kInvalidVertexShader;
	}

	const RHI::VertexShaderHandle handle = m_nextVertexShaderHandle++;
	m_vertexShaders.emplace(handle, GLCustomVertexShader{ vert, std::move(inputs) });
	return handle;
}

void OpenGLBackend::destroyVertexShader(RHI::VertexShaderHandle handle)
{
	const auto it = m_vertexShaders.find(handle);
	if (it == m_vertexShaders.end())
	{
		return;
	}
	ensureCurrentContext();
	for (auto progIt = m_customPrograms.begin(); progIt != m_customPrograms.end();)
	{
		const RHI::VertexShaderHandle progVs = static_cast<RHI::VertexShaderHandle>(progIt->first >> 32);
		if (progVs == handle)
		{
			if (m_boundProgram == progIt->second.program)
			{
				m_boundProgram = 0u;
				m_gl.UseProgram(0);
			}
			m_gl.DeleteProgram(progIt->second.program);
			progIt = m_customPrograms.erase(progIt);
		}
		else
		{
			++progIt;
		}
	}
	if (m_boundCustomVsHandle == handle)
	{
		m_customVsAttribsValid = false;
		m_boundCustomVsHandle = RHI::kInvalidVertexShader;
	}
	if (it->second.vertShader)
	{
		m_gl.DeleteShader(it->second.vertShader);
	}
	m_vertexShaders.erase(it);
}

// GeneralsX @performance Mr. Meeseeks 27/12/2026 Lazily link specialized canonical combiner variant programs.
GLuint OpenGLBackend::getOrCreateCanonicalVariantProgram(uint8_t combinerVariant, GLint &outFlipYLoc, float *&outLastFlipY)
{
	if (combinerVariant == 0u || combinerVariant >= 4u)
	{
		outFlipYLoc = m_shaders.canonicalFlipYLoc;
		outLastFlipY = &m_lastCanonicalFlipY;
		return m_shaders.canonicalProgram;
	}
	if (!m_shaders.canonicalVariantAttempted[combinerVariant])
	{
		m_shaders.canonicalVariantAttempted[combinerVariant] = true;
		GLuint frag = 0u;
		if (combinerVariant == RHI::kGfxCombinerVariant_NoDiscard) frag = m_shaders.combinerNoDiscardFrag;
		else if (combinerVariant == RHI::kGfxCombinerVariant_FastTex0Mod) frag = m_shaders.combinerFastTex0ModFrag;
		else if (combinerVariant == RHI::kGfxCombinerVariant_FastDiffuse) frag = m_shaders.combinerFastDiffuseFrag;
		if (frag && m_shaders.canonicalVert)
		{
			std::string err;
			const GLuint linked = linkGLProgramPair(m_gl, m_shaders.canonicalVert, frag, "CanonicalVariantProgram", err);
			if (linked)
			{
				m_shaders.canonicalVariantPrograms[combinerVariant] = linked;
				m_shaders.canonicalVariantFlipYLoc[combinerVariant] = m_gl.GetUniformLocation(linked, "u_flipY");
			}
			else
			{
				fprintf(stderr, "WARNING: OpenGLBackend canonical variant %u link failed: %s\n", static_cast<unsigned>(combinerVariant), err.c_str());
				fflush(stderr);
			}
		}
	}
	if (m_shaders.canonicalVariantPrograms[combinerVariant])
	{
		outFlipYLoc = m_shaders.canonicalVariantFlipYLoc[combinerVariant];
		outLastFlipY = &m_lastCanonicalVariantFlipY[combinerVariant];
		return m_shaders.canonicalVariantPrograms[combinerVariant];
	}
	outFlipYLoc = m_shaders.canonicalFlipYLoc;
	outLastFlipY = &m_lastCanonicalFlipY;
	return m_shaders.canonicalProgram;
}

// GeneralsX @performance Mr. Meeseeks 27/12/2026 Lazily link specialized FFP combiner variant programs by instancing mode.
GLuint OpenGLBackend::getOrCreateProgram(RHI::VertexShaderHandle vsHandle, RHI::PixelShaderHandle psHandle, uint8_t instancingMode, uint8_t combinerVariant)
{
	if (vsHandle == RHI::kInvalidVertexShader && psHandle == RHI::kInvalidPixelShader)
	{
		const uint8_t mode = instancingMode < 3u ? instancingMode : 0u;
		const uint8_t variant = combinerVariant < 4u ? combinerVariant : 0u;
		const GLuint baseProg = (mode == 2u) ? m_shaders.ffpBillboardProgram
			: ((mode == 1u) ? m_shaders.ffpInstancedProgram : m_shaders.ffpProgram);
		if (variant == 0u)
		{
			return baseProg;
		}
		if (!m_shaders.ffpVariantAttempted[mode][variant])
		{
			m_shaders.ffpVariantAttempted[mode][variant] = true;
			GLuint vert = (mode == 2u) ? m_shaders.ffpBillboardVert
				: ((mode == 1u) ? m_shaders.ffpInstancedVert : m_shaders.ffpVert);
			GLuint frag = 0u;
			if (variant == RHI::kGfxCombinerVariant_NoDiscard) frag = m_shaders.combinerNoDiscardFrag;
			else if (variant == RHI::kGfxCombinerVariant_FastTex0Mod) frag = m_shaders.combinerFastTex0ModFrag;
			else if (variant == RHI::kGfxCombinerVariant_FastDiffuse) frag = m_shaders.combinerFastDiffuseFrag;
			if (vert && frag)
			{
				std::string err;
				const GLuint linked = linkGLProgramPair(m_gl, vert, frag, "FfpVariantProgram", err);
				if (linked)
				{
					m_shaders.ffpVariantPrograms[mode][variant] = linked;
				}
				else
				{
					fprintf(stderr, "WARNING: OpenGLBackend ffp variant (mode=%u, variant=%u) link failed: %s\n",
						static_cast<unsigned>(mode), static_cast<unsigned>(variant), err.c_str());
					fflush(stderr);
				}
			}
		}
		return m_shaders.ffpVariantPrograms[mode][variant] ? m_shaders.ffpVariantPrograms[mode][variant] : baseProg;
	}

	RHI::VertexShaderHandle keyVs = vsHandle;
	if (vsHandle == RHI::kInvalidVertexShader)
	{
		if (instancingMode == 1u) keyVs = static_cast<RHI::VertexShaderHandle>(0xFFFFFFFEu);
		else if (instancingMode == 2u) keyVs = static_cast<RHI::VertexShaderHandle>(0xFFFFFFFDu);
	}
	const uint64_t key = makeProgramKey(keyVs, psHandle);
	const auto existing = m_customPrograms.find(key);
	if (existing != m_customPrograms.end())
	{
		return existing->second.program;
	}

	GLuint vertShader = (instancingMode == 2u)
		? m_shaders.ffpBillboardVert
		: ((instancingMode == 1u) ? m_shaders.ffpInstancedVert : m_shaders.ffpVert);
	if (vsHandle != RHI::kInvalidVertexShader)
	{
		const auto vsIt = m_vertexShaders.find(vsHandle);
		if (vsIt == m_vertexShaders.end() || !vsIt->second.vertShader)
		{
			return m_shaders.ffpProgram;
		}
		vertShader = vsIt->second.vertShader;
	}

	GLuint fragShader = m_shaders.combinerFrag;
	if (psHandle != RHI::kInvalidPixelShader)
	{
		const auto psIt = m_pixelShaders.find(psHandle);
		if (psIt == m_pixelShaders.end() || !psIt->second.fragShader)
		{
			fragShader = m_shaders.combinerFrag;
		}
		else
		{
			fragShader = psIt->second.fragShader;
		}
	}

	std::string err;
	GLuint program = linkGLProgramPair(m_gl, vertShader, fragShader, "CustomProgramPair", err);
	if (!program)
	{
		fprintf(stderr, "WARNING: OpenGLBackend::getOrCreateProgram link failed: %s\n", err.c_str());
		return m_shaders.ffpProgram;
	}
	const GLint flipYLoc = m_gl.GetUniformLocation(program, "u_flipY");
	m_customPrograms.emplace(key, GLCustomProgramEntry{ program, flipYLoc, 0.0f });
	return program;
}

RHI::TextureHandle OpenGLBackend::createTexture(const RHI::GfxTextureDesc &desc)
{
	if (!m_deviceReady || !desc.width || !desc.height)
	{
		return RHI::kInvalidTexture;
	}
	ensureCurrentContext();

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
	if (m_activeTexUnit != 0u)
	{
		m_gl.ActiveTexture(kGL_TEXTURE0);
		m_activeTexUnit = 0u;
	}
	m_gl.BindTexture(kGL_TEXTURE_2D, texId);
	m_boundTextures[0] = texId;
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
			m_gl.CompressedTexImage2D(kGL_TEXTURE_2D, static_cast<GLint>(level), glFmt,
				static_cast<GLsizei>(mipW), static_cast<GLsizei>(mipH), 0, imgSize, nullptr);
		}
		else
		{
			const GLenum uploadFmt = (desc.format == RHI::GfxPixelFormat::BGRA8Unorm) ? kGL_BGRA : kGL_RGBA;
			m_gl.TexImage2D(kGL_TEXTURE_2D, static_cast<GLint>(level), static_cast<GLint>(kGL_RGBA8),
				static_cast<GLsizei>(mipW), static_cast<GLsizei>(mipH), 0, uploadFmt, kGL_UNSIGNED_BYTE, nullptr);
		}
	}

	GLTextureResource resource;
	resource.id = texId;
	resource.desc = desc;
	resource.desc.mipLevels = mipLevels;
	return allocTextureSlot(resource);
}

void OpenGLBackend::destroyTexture(RHI::TextureHandle handle)
{
	GLTextureResource *tex = findTexture(handle);
	if (!tex)
	{
		return;
	}
	ensureCurrentContext();
	if (m_boundColorTarget == handle || m_boundDepthTarget == handle)
	{
		m_passInitialized = false;
		m_viewportValid = false;
		m_boundColorTarget = RHI::kInvalidTexture;
		m_boundDepthTarget = RHI::kInvalidTexture;
	}
	for (GLuint &boundTex : m_boundTextures)
	{
		if (boundTex == tex->id)
		{
			boundTex = 0u;
		}
	}
	m_validatedOffscreenFboKeys.clear();
	if (tex->id && m_gl.DeleteTextures)
	{
		m_gl.DeleteTextures(1, &tex->id);
	}
	m_textureSlots[handle].res = {};
	m_textureSlots[handle].alive = false;
	m_freeTextureHandles.push_back(handle);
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
	GLTextureResource *tex = findTexture(handle);
	if (!tex || !tex->id || !data || !width || !height || !rowCount)
	{
		return false;
	}
	if (mipLevel >= tex->desc.mipLevels)
	{
		return false;
	}
	ensureCurrentContext();

	if (m_activeTexUnit != 0u)
	{
		m_gl.ActiveTexture(kGL_TEXTURE0);
		m_activeTexUnit = 0u;
	}
	m_gl.BindTexture(kGL_TEXTURE_2D, tex->id);
	m_boundTextures[0] = tex->id;
	m_gl.PixelStorei(kGL_UNPACK_ALIGNMENT, 1);

	const RHI::GfxPixelFormat format = tex->desc.format;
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
			m_gl.PixelStorei(kGL_UNPACK_ROW_LENGTH, 0);
			m_gl.TexSubImage2D(kGL_TEXTURE_2D, static_cast<GLint>(mipLevel), 0, 0,
				static_cast<GLsizei>(width), static_cast<GLsizei>(height), uploadFmt, kGL_UNSIGNED_BYTE, data);
		}
		else if ((rowPitch % 4u) == 0u)
		{
			m_gl.PixelStorei(kGL_UNPACK_ROW_LENGTH, static_cast<GLint>(rowPitch / 4u));
			m_gl.TexSubImage2D(kGL_TEXTURE_2D, static_cast<GLint>(mipLevel), 0, 0,
				static_cast<GLsizei>(width), static_cast<GLsizei>(height), uploadFmt, kGL_UNSIGNED_BYTE, data);
			m_gl.PixelStorei(kGL_UNPACK_ROW_LENGTH, 0);
		}
		else
		{
			m_gl.PixelStorei(kGL_UNPACK_ROW_LENGTH, 0);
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

	return true;
}

OpenGLBackend::GLTextureResource *OpenGLBackend::findTexture(RHI::TextureHandle handle)
{
	if (handle > 0u && handle < m_textureSlots.size() && m_textureSlots[handle].alive)
	{
		return &m_textureSlots[handle].res;
	}
	return nullptr;
}

const OpenGLBackend::GLTextureResource *OpenGLBackend::findTexture(RHI::TextureHandle handle) const
{
	if (handle > 0u && handle < m_textureSlots.size() && m_textureSlots[handle].alive)
	{
		return &m_textureSlots[handle].res;
	}
	return nullptr;
}

RHI::TextureHandle OpenGLBackend::allocTextureSlot(const GLTextureResource &res)
{
	if (m_textureSlots.empty())
	{
		m_textureSlots.emplace_back(); // slot 0 reserved for kInvalidTexture
	}
	RHI::TextureHandle handle = RHI::kInvalidTexture;
	if (!m_freeTextureHandles.empty())
	{
		handle = m_freeTextureHandles.back();
		m_freeTextureHandles.pop_back();
		m_textureSlots[handle].alive = true;
		m_textureSlots[handle].res = res;
	}
	else
	{
		handle = static_cast<RHI::TextureHandle>(m_textureSlots.size());
		m_textureSlots.push_back(GLTextureSlot{ true, res });
	}
	return handle;
}

OpenGLBackend::GLBufferResource *OpenGLBackend::findBuffer(RHI::BufferHandle handle)
{
	if (handle > 0u && handle < m_bufferSlots.size() && m_bufferSlots[handle].alive)
	{
		return &m_bufferSlots[handle].res;
	}
	return nullptr;
}

RHI::BufferHandle OpenGLBackend::allocBufferSlot(const GLBufferResource &res)
{
	if (m_bufferSlots.empty())
	{
		m_bufferSlots.emplace_back(); // slot 0 reserved for kInvalidBuffer
	}
	RHI::BufferHandle handle = RHI::kInvalidBuffer;
	if (!m_freeBufferHandles.empty())
	{
		handle = m_freeBufferHandles.back();
		m_freeBufferHandles.pop_back();
		m_bufferSlots[handle].alive = true;
		m_bufferSlots[handle].res = res;
	}
	else
	{
		handle = static_cast<RHI::BufferHandle>(m_bufferSlots.size());
		m_bufferSlots.push_back(GLBufferSlot{ true, res });
	}
	return handle;
}

void OpenGLBackend::waitForSync(GLsync sync)
{
	if (!sync || !m_gl.ClientWaitSync)
	{
		return;
	}
	for (;;)
	{
		const GLenum r = m_gl.ClientWaitSync(sync, kGL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
		if (r == kGL_ALREADY_SIGNALED || r == kGL_CONDITION_SATISFIED || r == kGL_WAIT_FAILED)
		{
			break;
		}
	}
}

void OpenGLBackend::releasePersistentRingMappings()
{
	for (GLsync &s : m_ringFences)
	{
		if (s && m_gl.DeleteSync)
		{
			m_gl.DeleteSync(s);
		}
		s = nullptr;
	}
	if (m_gl.BindBuffer && m_gl.UnmapBuffer)
	{
		auto unmapIfMapped = [&](GLenum target, GLuint buf, uint8_t *&ptr) {
			if (ptr && buf)
			{
				m_gl.BindBuffer(target, buf);
				m_gl.UnmapBuffer(target);
			}
			ptr = nullptr;
		};
		unmapIfMapped(kGL_UNIFORM_BUFFER, m_vertexUBO, m_vertexUboMapped);
		unmapIfMapped(kGL_UNIFORM_BUFFER, m_combinerUBO, m_combinerUboMapped);
		unmapIfMapped(kGL_UNIFORM_BUFFER, m_vsCustomUBO, m_vsCustomUboMapped);
		unmapIfMapped(kGL_UNIFORM_BUFFER, m_psConstUBO, m_psConstUboMapped);
		unmapIfMapped(kGL_ARRAY_BUFFER, m_canonicalVBO, m_canonicalVboMapped);
		unmapIfMapped(kGL_ELEMENT_ARRAY_BUFFER, m_canonicalIBO, m_canonicalIboMapped);
		unmapIfMapped(kGL_ARRAY_BUFFER, m_instanceVBO, m_instanceVboMapped);
		m_gl.BindBuffer(kGL_UNIFORM_BUFFER, 0);
		m_gl.BindBuffer(kGL_ARRAY_BUFFER, 0);
		m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, 0);
	}
	else
	{
		m_vertexUboMapped = nullptr;
		m_combinerUboMapped = nullptr;
		m_vsCustomUboMapped = nullptr;
		m_psConstUboMapped = nullptr;
		m_canonicalVboMapped = nullptr;
		m_canonicalIboMapped = nullptr;
		m_instanceVboMapped = nullptr;
	}
	m_usePersistentRings = false;
	m_ringFrameIndex = 0u;
}

void OpenGLBackend::allocateStreamingRings()
{
	// GeneralsX @performance Mr. Meeseeks 25/12/2026 Triple-buffered persistent coherent mapped rings (GL_ARB_buffer_storage / GL 4.4+) with clean GL 3.3 fallback
	releasePersistentRingMappings();
	m_vertexUboOffset = 0u;
	m_combinerUboOffset = 0u;
	m_vsCustomUboOffset = 0u;
	m_psConstUboOffset = 0u;
	m_canonicalVertexCursor = 0u;
	m_canonicalIndexCursor = 0u;
	m_instanceCursor = 0u;

	if (m_caps.hasBufferStorage)
	{
		constexpr GLbitfield kPersistFlags = kGL_MAP_WRITE_BIT | kGL_MAP_PERSISTENT_BIT | kGL_MAP_COHERENT_BIT;
		auto allocPersistent = [&](GLenum target, GLuint buf, size_t sliceSize, uint8_t *&outPtr) -> bool {
			const GLsizeiptr totalSize = static_cast<GLsizeiptr>(sliceSize * kPersistentRingFrames);
			m_gl.BindBuffer(target, buf);
			m_gl.BufferStorage(target, totalSize, nullptr, kPersistFlags);
			void *mapped = m_gl.MapBufferRange(target, 0, totalSize, kPersistFlags);
			if (!mapped)
			{
				return false;
			}
			outPtr = static_cast<uint8_t *>(mapped);
			return true;
		};

		const bool ok =
			allocPersistent(kGL_UNIFORM_BUFFER, m_vertexUBO, kVertexUboRingBytes, m_vertexUboMapped) &&
			allocPersistent(kGL_UNIFORM_BUFFER, m_combinerUBO, kCombinerUboRingBytes, m_combinerUboMapped) &&
			allocPersistent(kGL_UNIFORM_BUFFER, m_vsCustomUBO, kVsCustomUboRingBytes, m_vsCustomUboMapped) &&
			allocPersistent(kGL_UNIFORM_BUFFER, m_psConstUBO, kPsConstUboRingBytes, m_psConstUboMapped) &&
			allocPersistent(kGL_ARRAY_BUFFER, m_canonicalVBO, m_canonicalVBOSize, m_canonicalVboMapped) &&
			allocPersistent(kGL_ELEMENT_ARRAY_BUFFER, m_canonicalIBO, m_canonicalIBOSize, m_canonicalIboMapped) &&
			allocPersistent(kGL_ARRAY_BUFFER, m_instanceVBO, m_instanceVBOSize, m_instanceVboMapped);

		if (ok)
		{
			m_usePersistentRings = true;
			m_ringFrameIndex = 0u;
			m_gl.BindBuffer(kGL_UNIFORM_BUFFER, 0);
			m_gl.BindBuffer(kGL_ARRAY_BUFFER, 0);
			m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, 0);
			return;
		}
		releasePersistentRingMappings();
		// Recreate immutable buffer names before falling back to mutable glBufferData
		m_gl.DeleteBuffers(1, &m_vertexUBO);
		m_gl.DeleteBuffers(1, &m_combinerUBO);
		m_gl.DeleteBuffers(1, &m_vsCustomUBO);
		m_gl.DeleteBuffers(1, &m_psConstUBO);
		m_gl.DeleteBuffers(1, &m_canonicalVBO);
		m_gl.DeleteBuffers(1, &m_canonicalIBO);
		m_gl.DeleteBuffers(1, &m_instanceVBO);
		m_gl.GenBuffers(1, &m_vertexUBO);
		m_gl.GenBuffers(1, &m_combinerUBO);
		m_gl.GenBuffers(1, &m_vsCustomUBO);
		m_gl.GenBuffers(1, &m_psConstUBO);
		m_gl.GenBuffers(1, &m_canonicalVBO);
		m_gl.GenBuffers(1, &m_canonicalIBO);
		m_gl.GenBuffers(1, &m_instanceVBO);
	}

	m_gl.BindBuffer(kGL_ARRAY_BUFFER, m_canonicalVBO);
	m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_canonicalVBOSize), nullptr, kGL_STREAM_DRAW);
	m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, m_canonicalIBO);
	m_gl.BufferData(kGL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_canonicalIBOSize), nullptr, kGL_STREAM_DRAW);
	m_gl.BindBuffer(kGL_ARRAY_BUFFER, m_instanceVBO);
	m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_instanceVBOSize), nullptr, kGL_STREAM_DRAW);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, m_vertexUBO);
	m_gl.BufferData(kGL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(kVertexUboRingBytes), nullptr, kGL_STREAM_DRAW);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, m_combinerUBO);
	m_gl.BufferData(kGL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(kCombinerUboRingBytes), nullptr, kGL_STREAM_DRAW);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, m_vsCustomUBO);
	m_gl.BufferData(kGL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(kVsCustomUboRingBytes), nullptr, kGL_STREAM_DRAW);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, m_psConstUBO);
	m_gl.BufferData(kGL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(kPsConstUboRingBytes), nullptr, kGL_STREAM_DRAW);
	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, 0);
	m_gl.BindBuffer(kGL_ARRAY_BUFFER, 0);
	m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, 0);
}

void OpenGLBackend::growPersistentCanonicalBuffer(bool isIndex, size_t neededBytes)
{
	for (GLsync &s : m_ringFences)
	{
		if (s)
		{
			waitForSync(s);
			m_gl.DeleteSync(s);
			s = nullptr;
		}
	}
	const size_t elemSize = isIndex ? sizeof(uint32_t) : sizeof(RHI::GfxCanonicalVertex);
	const size_t roundedNeeded = ((neededBytes + elemSize - 1u) / elemSize) * elemSize;
	GLenum target = isIndex ? kGL_ELEMENT_ARRAY_BUFFER : kGL_ARRAY_BUFFER;
	GLuint &buf = isIndex ? m_canonicalIBO : m_canonicalVBO;
	uint8_t *&mapped = isIndex ? m_canonicalIboMapped : m_canonicalVboMapped;
	size_t &sliceSize = isIndex ? m_canonicalIBOSize : m_canonicalVBOSize;
	size_t &cursor = isIndex ? m_canonicalIndexCursor : m_canonicalVertexCursor;

	const size_t newSliceSize = (std::max)(sliceSize * 2u, roundedNeeded);
	constexpr GLbitfield kPersistFlags = kGL_MAP_WRITE_BIT | kGL_MAP_PERSISTENT_BIT | kGL_MAP_COHERENT_BIT;
	if (mapped)
	{
		m_gl.BindBuffer(target, buf);
		m_gl.UnmapBuffer(target);
		mapped = nullptr;
	}
	m_gl.DeleteBuffers(1, &buf);
	m_gl.GenBuffers(1, &buf);
	m_gl.BindBuffer(target, buf);
	m_gl.BufferStorage(target, static_cast<GLsizeiptr>(newSliceSize * kPersistentRingFrames), nullptr, kPersistFlags);
	void *ptr = m_gl.MapBufferRange(target, 0, static_cast<GLsizeiptr>(newSliceSize * kPersistentRingFrames), kPersistFlags);
	mapped = static_cast<uint8_t *>(ptr);
	sliceSize = newSliceSize;
	cursor = 0u;
	if (m_canonicalVAO)
	{
		m_gl.BindVertexArray(m_canonicalVAO);
		if (isIndex)
		{
			m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, buf);
		}
		else
		{
			const GLsizei canonicalStride = static_cast<GLsizei>(sizeof(RHI::GfxCanonicalVertex));
			m_gl.BindBuffer(kGL_ARRAY_BUFFER, buf);
			m_gl.VertexAttribPointer(0, 4, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, position)));
			m_gl.VertexAttribPointer(1, 4, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, color)));
			m_gl.VertexAttribPointer(2, 2, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv)));
			m_gl.VertexAttribPointer(3, 2, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 2));
			m_gl.VertexAttribPointer(4, 2, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 4));
			m_gl.VertexAttribPointer(5, 2, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, uv) + sizeof(float) * 6));
			m_gl.VertexAttribPointer(6, 1, kGL_FLOAT, kGL_FALSE, canonicalStride, reinterpret_cast<const void *>(offsetof(RHI::GfxCanonicalVertex, fog)));
		}
		m_boundVAO = m_canonicalVAO;
	}
}

bool OpenGLBackend::copyTexture(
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
	GLTextureResource *dstTex = findTexture(dst);
	if (!dstTex || !dstTex->id || dstMip >= dstTex->desc.mipLevels)
	{
		return false;
	}

	ensureCurrentContext();
	if (src == RHI::kInvalidTexture)
	{
		resolveMsaaBackbufferIfNeeded();
		srcMip = 0u;
	}

	uint32_t srcW = 0u;
	uint32_t srcH = 0u;
	GLuint srcId = 0u;
	if (src == RHI::kInvalidTexture)
	{
		srcW = m_swapchain.width ? m_swapchain.width : 1024u;
		srcH = m_swapchain.height ? m_swapchain.height : 768u;
	}
	else
	{
		GLTextureResource *srcTex = findTexture(src);
		if (!srcTex || !srcTex->id || srcMip >= srcTex->desc.mipLevels)
		{
			return false;
		}
		srcId = srcTex->id;
		srcW = (std::max)(1u, srcTex->desc.width >> srcMip);
		srcH = (std::max)(1u, srcTex->desc.height >> srcMip);
	}

	const uint32_t dstW = (std::max)(1u, dstTex->desc.width >> dstMip);
	const uint32_t dstH = (std::max)(1u, dstTex->desc.height >> dstMip);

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

	m_gl.Disable(kGL_SCISSOR_TEST);
	m_stateCacheValid = false;

	GLint srcX0 = static_cast<GLint>(left);
	GLint srcY0 = static_cast<GLint>(top);
	GLint srcX1 = static_cast<GLint>(left + copyW);
	GLint srcY1 = static_cast<GLint>(top + copyH);

	if (src == RHI::kInvalidTexture)
	{
		m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, 0);
		m_gl.ReadBuffer(kGL_BACK);
		const int fbW = m_cachedFbWidth > 0 ? m_cachedFbWidth : static_cast<int>(srcW);
		const int fbH = m_cachedFbHeight > 0 ? m_cachedFbHeight : static_cast<int>(srcH);
		const double sx = static_cast<double>(fbW) / static_cast<double>(srcW);
		const double sy = static_cast<double>(fbH) / static_cast<double>(srcH);
		srcX0 = static_cast<GLint>(left * sx);
		srcX1 = static_cast<GLint>((left + copyW) * sx);
		// Flip vertically from bottom-left FBO 0 into top-down offscreen texture
		srcY0 = static_cast<GLint>(fbH - static_cast<int>(top * sy));
		srcY1 = static_cast<GLint>(fbH - static_cast<int>((top + copyH) * sy));
	}
	else
	{
		m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, m_readbackFBO);
		m_gl.FramebufferTexture2D(kGL_READ_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, kGL_TEXTURE_2D, srcId, static_cast<GLint>(srcMip));
		m_gl.ReadBuffer(kGL_COLOR_ATTACHMENT0);
	}

	m_gl.BindFramebuffer(kGL_DRAW_FRAMEBUFFER, m_offscreenFBO);
	m_gl.FramebufferTexture2D(kGL_DRAW_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, kGL_TEXTURE_2D, dstTex->id, static_cast<GLint>(dstMip));
	m_gl.FramebufferRenderbuffer(kGL_DRAW_FRAMEBUFFER, kGL_DEPTH_STENCIL_ATTACHMENT, kGL_RENDERBUFFER, 0);
	m_gl.DrawBuffer(kGL_COLOR_ATTACHMENT0);

	m_gl.BlitFramebuffer(
		srcX0, srcY0, srcX1, srcY1,
		static_cast<GLint>(dstX), static_cast<GLint>(dstY),
		static_cast<GLint>(dstX + copyW), static_cast<GLint>(dstY + copyH),
		kGL_COLOR_BUFFER_BIT,
		(src == RHI::kInvalidTexture && (srcX1 - srcX0 != static_cast<GLint>(copyW) || srcY0 - srcY1 != static_cast<GLint>(copyH)))
			? kGL_LINEAR : kGL_NEAREST);

	m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, 0);
	m_gl.BindFramebuffer(kGL_DRAW_FRAMEBUFFER, 0);
	m_passInitialized = false;
	m_viewportValid = false;
	return true;
}

bool OpenGLBackend::readbackTexture(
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
	ensureCurrentContext();

	uint32_t texW = 0u;
	uint32_t texH = 0u;
	bool fromBackbuffer = (src == RHI::kInvalidTexture);
	if (fromBackbuffer)
	{
		resolveMsaaBackbufferIfNeeded();
		refreshFramebufferPixelSize();
		texW = m_cachedFbWidth > 0 ? static_cast<uint32_t>(m_cachedFbWidth) : (m_swapchain.width ? m_swapchain.width : 1024u);
		texH = m_cachedFbHeight > 0 ? static_cast<uint32_t>(m_cachedFbHeight) : (m_swapchain.height ? m_swapchain.height : 768u);
		m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, 0);
		m_gl.ReadBuffer(kGL_BACK);
	}
	else
	{
		GLTextureResource *srcTex = findTexture(src);
		if (!srcTex || !srcTex->id || srcMip >= srcTex->desc.mipLevels)
		{
			return false;
		}
		texW = (std::max)(1u, srcTex->desc.width >> srcMip);
		texH = (std::max)(1u, srcTex->desc.height >> srcMip);
		m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, m_readbackFBO);
		m_gl.FramebufferTexture2D(kGL_READ_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, kGL_TEXTURE_2D, srcTex->id, static_cast<GLint>(srcMip));
		m_gl.ReadBuffer(kGL_COLOR_ATTACHMENT0);
	}

	const uint32_t left = srcRect ? (std::min)(srcRect->left, texW) : 0u;
	const uint32_t top = srcRect ? (std::min)(srcRect->top, texH) : 0u;
	const uint32_t right = srcRect ? (std::min)(srcRect->right, texW) : texW;
	const uint32_t bottom = srcRect ? (std::min)(srcRect->bottom, texH) : texH;
	if (right <= left || bottom <= top)
	{
		m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, 0);
		return false;
	}

	const uint32_t copyW = right - left;
	const uint32_t copyH = bottom - top;
	const uint32_t rowBytes = copyW * 4u;
	if (outRowPitch < rowBytes)
	{
		m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, 0);
		return false;
	}

	std::vector<uint8_t> scratch(static_cast<size_t>(rowBytes) * copyH);
	m_gl.PixelStorei(kGL_PACK_ALIGNMENT, 1);
	m_gl.PixelStorei(kGL_PACK_ROW_LENGTH, 0);
	const GLint glY = fromBackbuffer ? static_cast<GLint>(texH - bottom) : static_cast<GLint>(top);
	m_gl.ReadPixels(
		static_cast<GLint>(left),
		glY,
		static_cast<GLsizei>(copyW),
		static_cast<GLsizei>(copyH),
		kGL_RGBA,
		kGL_UNSIGNED_BYTE,
		scratch.data());

	for (uint32_t y = 0u; y < copyH; ++y)
	{
		const uint32_t srcRow = fromBackbuffer ? (copyH - 1u - y) : y;
		std::memcpy(
			outBuffer + static_cast<size_t>(y) * outRowPitch,
			scratch.data() + static_cast<size_t>(srcRow) * rowBytes,
			rowBytes);
	}

	m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, 0);
	m_passInitialized = false;
	return true;
}

void OpenGLBackend::setGammaRamp(const uint16_t red[256], const uint16_t green[256], const uint16_t blue[256])
{
	if (!m_deviceReady || !m_gammaTexture || !red || !green || !blue)
	{
		return;
	}
	ensureCurrentContext();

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
	m_gammaEnabled = !isIdentity;

	m_gl.ActiveTexture(kGL_TEXTURE0 + 4u);
	m_activeTexUnit = 4u;
	m_gl.BindTexture(kGL_TEXTURE_2D, m_gammaTexture);
	m_boundTextures[4] = m_gammaTexture;
	m_gl.PixelStorei(kGL_UNPACK_ALIGNMENT, 1);
	m_gl.PixelStorei(kGL_UNPACK_ROW_LENGTH, 0);
	m_gl.TexSubImage2D(kGL_TEXTURE_2D, 0, 0, 0, 256, 1, kGL_RGBA, kGL_UNSIGNED_BYTE, lut.data());
	m_hasLastCombinerBlock = false;
}

RHI::BufferHandle OpenGLBackend::createBuffer(const RHI::GfxBufferDesc &desc)
{
	if (!m_deviceReady || !desc.sizeBytes)
	{
		return RHI::kInvalidBuffer;
	}
	ensureCurrentContext();

	GLuint bufId = 0;
	m_gl.GenBuffers(1, &bufId);
	if (!bufId)
	{
		return RHI::kInvalidBuffer;
	}

	const GLenum target = (desc.type == RHI::GfxBufferType::Index) ? kGL_ELEMENT_ARRAY_BUFFER : kGL_ARRAY_BUFFER;
	const GLenum usage = (desc.usage == RHI::GfxBufferUsage::Dynamic) ? kGL_STREAM_DRAW : kGL_STATIC_DRAW;
	if (target == kGL_ELEMENT_ARRAY_BUFFER && m_boundVAO != 0u)
	{
		m_gl.BindVertexArray(0);
		m_boundVAO = 0u;
	}
	m_gl.BindBuffer(target, bufId);
	m_gl.BufferData(target, static_cast<GLsizeiptr>(desc.sizeBytes), nullptr, usage);
	m_gl.BindBuffer(target, 0);

	return allocBufferSlot(GLBufferResource{ bufId, target, usage, false, desc });
}

void OpenGLBackend::destroyBuffer(RHI::BufferHandle handle)
{
	GLBufferResource *buf = findBuffer(handle);
	if (!buf)
	{
		return;
	}
	ensureCurrentContext();
	if (buf->mapped)
	{
		m_gl.BindBuffer(buf->target, buf->id);
		m_gl.UnmapBuffer(buf->target);
		m_gl.BindBuffer(buf->target, 0);
	}
	if (buf->id == m_boundFfpVB)
	{
		m_boundFfpVB = 0u;
		m_ffpAttribsValid = false;
	}
	if (buf->id == m_boundFfpIB)
	{
		m_boundFfpIB = 0u;
	}
	if (buf->id == m_boundInstFfpVB)
	{
		m_boundInstFfpVB = 0u;
		m_instFfpAttribsValid = false;
	}
	if (buf->id == m_boundInstFfpIB)
	{
		m_boundInstFfpIB = 0u;
	}
	if (buf->id == m_boundCustomVB)
	{
		m_boundCustomVB = 0u;
		m_customVsAttribsValid = false;
	}
	if (buf->id == m_boundCustomIB)
	{
		m_boundCustomIB = 0u;
	}
	if (buf->id && m_gl.DeleteBuffers)
	{
		m_gl.DeleteBuffers(1, &buf->id);
	}
	m_bufferSlots[handle].res = {};
	m_bufferSlots[handle].alive = false;
	m_freeBufferHandles.push_back(handle);
}

bool OpenGLBackend::updateBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	const void *data,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	GLBufferResource *resPtr = findBuffer(handle);
	if (!resPtr || !resPtr->id || !data || !sizeBytes)
	{
		return false;
	}
	if (static_cast<size_t>(offsetBytes) + sizeBytes > resPtr->desc.sizeBytes)
	{
		return false;
	}
	ensureCurrentContext();

	const GLBufferResource &res = *resPtr;
	if (res.target == kGL_ELEMENT_ARRAY_BUFFER && m_boundVAO != 0u)
	{
		m_gl.BindVertexArray(0);
		m_boundVAO = 0u;
	}
	m_gl.BindBuffer(res.target, res.id);
	if (mode == RHI::GfxBufferUpdateMode::Discard && offsetBytes == 0u && sizeBytes == res.desc.sizeBytes)
	{
		m_gl.BufferData(res.target, static_cast<GLsizeiptr>(res.desc.sizeBytes), data, res.usageHint);
	}
	else if (mode == RHI::GfxBufferUpdateMode::Discard && offsetBytes == 0u)
	{
		m_gl.BufferData(res.target, static_cast<GLsizeiptr>(res.desc.sizeBytes), nullptr, res.usageHint);
		void *mapped = m_gl.MapBufferRange(
			res.target,
			0,
			static_cast<GLsizeiptr>(sizeBytes),
			kGL_MAP_WRITE_BIT | kGL_MAP_UNSYNCHRONIZED_BIT);
		if (mapped)
		{
			std::memcpy(mapped, data, sizeBytes);
			m_gl.UnmapBuffer(res.target);
		}
		else
		{
			m_gl.BufferSubData(res.target, 0, static_cast<GLsizeiptr>(sizeBytes), data);
		}
	}
	else if (mode == RHI::GfxBufferUpdateMode::NoOverwrite)
	{
		void *mapped = m_gl.MapBufferRange(
			res.target,
			static_cast<GLintptr>(offsetBytes),
			static_cast<GLsizeiptr>(sizeBytes),
			kGL_MAP_WRITE_BIT | kGL_MAP_UNSYNCHRONIZED_BIT);
		if (mapped)
		{
			std::memcpy(mapped, data, sizeBytes);
			m_gl.UnmapBuffer(res.target);
		}
		else
		{
			m_gl.BufferSubData(res.target, static_cast<GLintptr>(offsetBytes), static_cast<GLsizeiptr>(sizeBytes), data);
		}
	}
	else
	{
		m_gl.BufferSubData(res.target, static_cast<GLintptr>(offsetBytes), static_cast<GLsizeiptr>(sizeBytes), data);
	}
	m_gl.BindBuffer(res.target, 0);
	return true;
}

void *OpenGLBackend::mapBuffer(
	RHI::BufferHandle handle,
	uint32_t offsetBytes,
	uint32_t sizeBytes,
	RHI::GfxBufferUpdateMode mode)
{
	GLBufferResource *resPtr = findBuffer(handle);
	if (!resPtr || !resPtr->id || !sizeBytes || resPtr->mapped)
	{
		return nullptr;
	}
	if (static_cast<size_t>(offsetBytes) + sizeBytes > resPtr->desc.sizeBytes)
	{
		return nullptr;
	}
	ensureCurrentContext();

	GLBufferResource &res = *resPtr;
	if (res.target == kGL_ELEMENT_ARRAY_BUFFER && m_boundVAO != 0u)
	{
		m_gl.BindVertexArray(0);
		m_boundVAO = 0u;
	}
	m_gl.BindBuffer(res.target, res.id);

	GLbitfield access = kGL_MAP_WRITE_BIT;
	if (mode == RHI::GfxBufferUpdateMode::Discard && offsetBytes == 0u)
	{
		m_gl.BufferData(res.target, static_cast<GLsizeiptr>(res.desc.sizeBytes), nullptr, res.usageHint);
		access |= kGL_MAP_UNSYNCHRONIZED_BIT;
	}
	else if (mode == RHI::GfxBufferUpdateMode::Discard)
	{
		access |= kGL_MAP_INVALIDATE_RANGE_BIT;
	}
	else if (mode == RHI::GfxBufferUpdateMode::NoOverwrite)
	{
		access |= kGL_MAP_UNSYNCHRONIZED_BIT;
	}

	void *ptr = m_gl.MapBufferRange(res.target, static_cast<GLintptr>(offsetBytes), static_cast<GLsizeiptr>(sizeBytes), access);
	m_gl.BindBuffer(res.target, 0);
	if (ptr)
	{
		res.mapped = true;
	}
	return ptr;
}

void OpenGLBackend::unmapBuffer(RHI::BufferHandle handle)
{
	GLBufferResource *resPtr = findBuffer(handle);
	if (!resPtr || !resPtr->id || !resPtr->mapped)
	{
		return;
	}
	ensureCurrentContext();
	if (resPtr->target == kGL_ELEMENT_ARRAY_BUFFER && m_boundVAO != 0u)
	{
		m_gl.BindVertexArray(0);
		m_boundVAO = 0u;
	}
	m_gl.BindBuffer(resPtr->target, resPtr->id);
	m_gl.UnmapBuffer(resPtr->target);
	m_gl.BindBuffer(resPtr->target, 0);
	resPtr->mapped = false;
}

GLuint OpenGLBackend::ensureOffscreenDepthRBO(uint32_t width, uint32_t height)
{
	const uint64_t key = makeDepthKey(width, height);
	const auto it = m_offscreenDepthRBOs.find(key);
	if (it != m_offscreenDepthRBOs.end())
	{
		return it->second;
	}
	GLuint rbo = 0u;
	m_gl.GenRenderbuffers(1, &rbo);
	if (!rbo)
	{
		return 0u;
	}
	m_gl.BindRenderbuffer(kGL_RENDERBUFFER, rbo);
	m_gl.RenderbufferStorage(kGL_RENDERBUFFER, kGL_DEPTH24_STENCIL8, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
	m_gl.BindRenderbuffer(kGL_RENDERBUFFER, 0);
	m_offscreenDepthRBOs.emplace(key, rbo);
	return rbo;
}

bool OpenGLBackend::ensureMsaaFramebuffer(uint32_t width, uint32_t height, uint32_t samples)
{
	if (!width || !height || samples <= 1u)
	{
		return false;
	}
	if (m_msaaFBO && m_msaaWidth == width && m_msaaHeight == height && m_msaaSamples == samples)
	{
		return true;
	}

	if (!m_msaaFBO) m_gl.GenFramebuffers(1, &m_msaaFBO);
	if (!m_msaaColorRBO) m_gl.GenRenderbuffers(1, &m_msaaColorRBO);
	if (!m_msaaDepthRBO) m_gl.GenRenderbuffers(1, &m_msaaDepthRBO);
	if (!m_msaaFBO || !m_msaaColorRBO || !m_msaaDepthRBO)
	{
		return false;
	}

	m_gl.BindRenderbuffer(kGL_RENDERBUFFER, m_msaaColorRBO);
	m_gl.RenderbufferStorageMultisample(kGL_RENDERBUFFER, static_cast<GLsizei>(samples), kGL_RGBA8, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
	m_gl.BindRenderbuffer(kGL_RENDERBUFFER, m_msaaDepthRBO);
	m_gl.RenderbufferStorageMultisample(kGL_RENDERBUFFER, static_cast<GLsizei>(samples), kGL_DEPTH24_STENCIL8, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
	m_gl.BindRenderbuffer(kGL_RENDERBUFFER, 0);

	m_gl.BindFramebuffer(kGL_FRAMEBUFFER, m_msaaFBO);
	m_gl.FramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, kGL_RENDERBUFFER, m_msaaColorRBO);
	m_gl.FramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_DEPTH_STENCIL_ATTACHMENT, kGL_RENDERBUFFER, m_msaaDepthRBO);
	const bool complete = (m_gl.CheckFramebufferStatus(kGL_FRAMEBUFFER) == kGL_FRAMEBUFFER_COMPLETE);
	m_gl.BindFramebuffer(kGL_FRAMEBUFFER, 0);

	if (complete)
	{
		m_msaaWidth = width;
		m_msaaHeight = height;
		m_msaaSamples = samples;
		return true;
	}
	return false;
}

void OpenGLBackend::resolveMsaaBackbufferIfNeeded()
{
	if (!m_msaaDirty || !m_msaaFBO || !m_msaaWidth || !m_msaaHeight)
	{
		return;
	}
	m_gl.Disable(kGL_SCISSOR_TEST);
	m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, m_msaaFBO);
	m_gl.ReadBuffer(kGL_COLOR_ATTACHMENT0);
	m_gl.BindFramebuffer(kGL_DRAW_FRAMEBUFFER, 0);
	m_gl.DrawBuffer(kGL_BACK);
	m_gl.BlitFramebuffer(
		0, 0, static_cast<GLint>(m_msaaWidth), static_cast<GLint>(m_msaaHeight),
		0, 0, static_cast<GLint>(m_msaaWidth), static_cast<GLint>(m_msaaHeight),
		kGL_COLOR_BUFFER_BIT, kGL_NEAREST);
	m_gl.BindFramebuffer(kGL_READ_FRAMEBUFFER, 0);
	m_gl.BindFramebuffer(kGL_DRAW_FRAMEBUFFER, 0);
	m_msaaDirty = false;
	m_passInitialized = false;
	m_stateCacheValid = false;
}

void OpenGLBackend::refreshFramebufferPixelSize()
{
#ifdef SAGE_USE_SDL3
	if (m_window)
	{
		if ((SDL_GetWindowFlags(m_window) & SDL_WINDOW_EXTERNAL) != 0)
		{
			if (m_swapchain.width > 0u && m_swapchain.height > 0u)
			{
				m_cachedFbWidth = static_cast<int>(m_swapchain.width);
				m_cachedFbHeight = static_cast<int>(m_swapchain.height);
			}
			return;
		}
		int pixW = 0;
		int pixH = 0;
		SDL_GetWindowSizeInPixels(m_window, &pixW, &pixH);
		if (pixW > 0 && pixH > 0)
		{
			m_cachedFbWidth = pixW;
			m_cachedFbHeight = pixH;
		}
	}
#endif
}

void OpenGLBackend::resetStateCache()
{
	m_stateCacheValid = false;
	m_cachedPipeline = {};
	m_cachedFrontFace = 0u;
	m_boundProgram = 0u;
	m_boundVAO = 0u;
	m_activeTexUnit = 0xFFFFFFFFu;
	m_boundTextures.fill(0u);
	m_boundSamplers.fill(0u);
	m_ffpAttribsValid = false;
	m_boundFfpVB = 0u;
	m_boundFfpIB = 0u;
	m_boundFfpOffset = 0u;
	m_boundFfpLayout = {};
	m_instFfpAttribsValid = false;
	m_boundInstFfpVB = 0u;
	m_boundInstFfpIB = 0u;
	m_boundInstFfpOffset = 0u;
	m_boundInstFfpLayout = {};
	m_customVsAttribsValid = false;
	m_boundCustomVB = 0u;
	m_boundCustomIB = 0u;
	m_boundCustomOffset = 0u;
	m_boundCustomVsHandle = RHI::kInvalidVertexShader;
	m_boundCustomStride = 0u;
	m_lastCanonicalFlipY = 0.0f;
	for (float &v : m_lastCanonicalVariantFlipY)
	{
		v = 0.0f;
	}
	m_hasLastCombinerBlock = false;
	m_lastCombinerVersion = 0u;
	m_lastCombinerGamma = false;
	m_hasLastPsConstBlock = false;
	m_hasLastVsCustomBlock = false;
	m_hasLastVertexBlock = false;
	m_lastVertexUniformVersion = 0u;
}

void OpenGLBackend::applyViewport(const RHI::GfxViewport &viewport)
{
	m_currentViewport = viewport;
	m_viewportValid = true;
	const uint32_t logicalW = m_targetWidth ? m_targetWidth : 1u;
	const uint32_t logicalH = m_targetHeight ? m_targetHeight : 1u;

	int fbW = static_cast<int>(logicalW);
	int fbH = static_cast<int>(logicalH);
	if (!m_activeOffscreen && m_cachedFbWidth > 0 && m_cachedFbHeight > 0)
	{
		fbW = m_cachedFbWidth;
		fbH = m_cachedFbHeight;
	}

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

void OpenGLBackend::applyScissorRect(int x, int y, int width, int height)
{
	m_gl.Scissor(x, y, (std::max)(0, width), (std::max)(0, height));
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
	ensureCurrentContext();
	if (target.colorTexture == RHI::kInvalidTexture && !m_fbSizeRefreshedThisFrame)
	{
		refreshFramebufferPixelSize();
		m_fbSizeRefreshedThisFrame = true;
	}
	// GeneralsX @feature Mr. Meeseeks 29/12/2026 Begin optional GL_TIME_ELAPSED query for DRS
	if (!m_gpuTimerFrameOpen &&
		m_gl.GenQueries && m_gl.BeginQuery && m_gl.EndQuery &&
		m_gl.GetQueryObjectuiv && m_gl.GetQueryObjectui64v)
	{
		if (m_gpuTimerQueries[0] == 0u)
		{
			m_gl.GenQueries(static_cast<GLsizei>(kGpuTimerSlots), m_gpuTimerQueries.data());
		}
		const GLuint q = m_gpuTimerQueries[m_gpuTimerWriteIdx];
		if (q != 0u && !m_gpuTimerActive[m_gpuTimerWriteIdx])
		{
			m_gl.BeginQuery(kGL_TIME_ELAPSED, q);
			m_gpuTimerFrameOpen = true;
		}
	}

	const bool useMsaa = (target.colorTexture == RHI::kInvalidTexture &&
		target.depthTexture == RHI::kInvalidTexture &&
		m_swapchain.sampleCount >= 4u &&
		m_caps.maxSamples >= 4);

	const bool targetChanged = !m_passInitialized ||
		target.colorTexture != m_boundColorTarget ||
		target.colorMipLevel != m_boundColorMip ||
		target.depthTexture != m_boundDepthTarget ||
		target.depthMipLevel != m_boundDepthMip ||
		target.useDefaultDepth != m_boundUseDefaultDepth;

	if (targetChanged)
	{
		if (target.colorTexture != RHI::kInvalidTexture)
		{
			GLTextureResource *colorTex = findTexture(target.colorTexture);
			if (!colorTex || !colorTex->id)
			{
				return false;
			}
			m_activeOffscreen = true;
			m_targetWidth = (std::max)(1u, colorTex->desc.width >> target.colorMipLevel);
			m_targetHeight = (std::max)(1u, colorTex->desc.height >> target.colorMipLevel);

			m_gl.BindFramebuffer(kGL_FRAMEBUFFER, m_offscreenFBO);
			m_gl.FramebufferTexture2D(kGL_FRAMEBUFFER, kGL_COLOR_ATTACHMENT0, kGL_TEXTURE_2D,
				colorTex->id, static_cast<GLint>(target.colorMipLevel));

			bool attachedDepth = false;
			uint32_t depthAttId = 0u;
			bool depthIsRbo = false;
			if (target.depthTexture != RHI::kInvalidTexture)
			{
				GLTextureResource *depthTex = findTexture(target.depthTexture);
				if (depthTex && depthTex->id)
				{
					m_gl.FramebufferTexture2D(kGL_FRAMEBUFFER, kGL_DEPTH_STENCIL_ATTACHMENT, kGL_TEXTURE_2D,
						depthTex->id, static_cast<GLint>(target.depthMipLevel));
					attachedDepth = true;
					depthAttId = depthTex->id;
				}
			}
			else if (target.useDefaultDepth)
			{
				const GLuint rbo = ensureOffscreenDepthRBO(m_targetWidth, m_targetHeight);
				if (rbo)
				{
					m_gl.FramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_DEPTH_STENCIL_ATTACHMENT, kGL_RENDERBUFFER, rbo);
					attachedDepth = true;
					depthAttId = rbo;
					depthIsRbo = true;
				}
			}
			if (!attachedDepth)
			{
				m_gl.FramebufferRenderbuffer(kGL_FRAMEBUFFER, kGL_DEPTH_STENCIL_ATTACHMENT, kGL_RENDERBUFFER, 0);
			}

			// GeneralsX @performance Mr. Meeseeks 25/12/2026 Validate each offscreen FBO attachment combination once instead of on every target switch
			uint64_t fboKey = static_cast<uint64_t>(colorTex->id);
			fboKey ^= static_cast<uint64_t>(target.colorMipLevel & 0xffu) << 32;
			fboKey ^= static_cast<uint64_t>(depthAttId) * 0x9e3779b97f4a7c15ull;
			fboKey ^= static_cast<uint64_t>(target.depthMipLevel & 0xffu) << 40;
			if (depthIsRbo) fboKey ^= (1ull << 63);
			if (m_validatedOffscreenFboKeys.find(fboKey) == m_validatedOffscreenFboKeys.end())
			{
				if (m_gl.CheckFramebufferStatus(kGL_FRAMEBUFFER) != kGL_FRAMEBUFFER_COMPLETE)
				{
					m_gl.BindFramebuffer(kGL_FRAMEBUFFER, 0);
					m_activeOffscreen = false;
					m_passInitialized = false;
					m_boundColorTarget = RHI::kInvalidTexture;
					m_boundDepthTarget = RHI::kInvalidTexture;
					m_viewportValid = false;
					return false;
				}
				m_validatedOffscreenFboKeys.insert(fboKey);
			}
		}
		else
		{
			m_activeOffscreen = false;
			m_targetWidth = m_swapchain.width ? m_swapchain.width : 1024u;
			m_targetHeight = m_swapchain.height ? m_swapchain.height : 768u;
			const int fbW = m_cachedFbWidth > 0 ? m_cachedFbWidth : static_cast<int>(m_targetWidth);
			const int fbH = m_cachedFbHeight > 0 ? m_cachedFbHeight : static_cast<int>(m_targetHeight);
			if (useMsaa && ensureMsaaFramebuffer(static_cast<uint32_t>(fbW), static_cast<uint32_t>(fbH), 4u))
			{
				m_gl.BindFramebuffer(kGL_FRAMEBUFFER, m_msaaFBO);
				m_msaaDirty = true;
			}
			else
			{
				m_gl.BindFramebuffer(kGL_FRAMEBUFFER, 0);
			}
		}

		m_passInitialized = true;
		m_boundColorTarget = target.colorTexture;
		m_boundColorMip = target.colorMipLevel;
		m_boundDepthTarget = target.depthTexture;
		m_boundDepthMip = target.depthMipLevel;
		m_boundUseDefaultDepth = target.useDefaultDepth;
	}

	if (!m_viewportValid || targetChanged || !viewportsEqual(viewport, m_currentViewport))
	{
		applyViewport(viewport);
	}

	if (clear.flags != RHI::GfxClear_None)
	{
		GLbitfield mask = 0u;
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
			const uint32_t logicalW = m_targetWidth ? m_targetWidth : 1u;
			const uint32_t logicalH = m_targetHeight ? m_targetHeight : 1u;
			const int fbW = (!m_activeOffscreen && m_cachedFbWidth > 0) ? m_cachedFbWidth : static_cast<int>(logicalW);
			const int fbH = (!m_activeOffscreen && m_cachedFbHeight > 0) ? m_cachedFbHeight : static_cast<int>(logicalH);
			const double scaleX = static_cast<double>(fbW) / static_cast<double>(logicalW);
			const double scaleY = static_cast<double>(fbH) / static_cast<double>(logicalH);

			if (clear.rectCount > 0u)
			{
				m_gl.Enable(kGL_SCISSOR_TEST);
				const uint32_t rectNum = (std::min)(clear.rectCount, static_cast<uint32_t>(clear.rects.size()));
				for (uint32_t i = 0u; i < rectNum; ++i)
				{
					const RHI::GfxRect &r = clear.rects[i];
					if (r.right <= r.left || r.bottom <= r.top)
					{
						continue;
					}
					const int sx0 = static_cast<int>(r.left * scaleX);
					const int sx1 = static_cast<int>(r.right * scaleX);
					const int sy0 = static_cast<int>(r.top * scaleY);
					const int sy1 = static_cast<int>(r.bottom * scaleY);
					const int sw = sx1 - sx0;
					const int sh = sy1 - sy0;
					const int glY = m_activeOffscreen ? sy0 : (fbH - sy1);
					applyScissorRect(sx0, glY, sw, sh);
					m_gl.Clear(mask);
				}
				m_gl.Disable(kGL_SCISSOR_TEST);
			}
			else
			{
				const bool subViewport =
					viewport.x > 0u ||
					viewport.y > 0u ||
					viewport.width < logicalW ||
					viewport.height < logicalH;
				if (subViewport)
				{
					const int sx = static_cast<int>(viewport.x * scaleX);
					const int sw = static_cast<int>((std::max)(1.0, viewport.width * scaleX));
					const int sh = static_cast<int>((std::max)(1.0, viewport.height * scaleY));
					const int glY = m_activeOffscreen
						? static_cast<int>(viewport.y * scaleY)
						: (fbH - static_cast<int>(viewport.y * scaleY) - sh);
					m_gl.Enable(kGL_SCISSOR_TEST);
					applyScissorRect(sx, glY, sw, sh);
					m_gl.Clear(mask);
					m_gl.Disable(kGL_SCISSOR_TEST);
				}
				else
				{
					m_gl.Disable(kGL_SCISSOR_TEST);
					m_gl.Clear(mask);
				}
			}
		}
		m_stateCacheValid = false;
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
	ensureCurrentContext();
	applyViewport(viewport);
}

GLuint OpenGLBackend::getOrCreateSampler(const RHI::GfxSamplerState &state)
{
	GLSamplerKey key;
	key.addressU = static_cast<uint8_t>(state.addressU);
	key.addressV = static_cast<uint8_t>(state.addressV);
	key.magFilter = static_cast<uint8_t>(state.magFilter);
	key.minFilter = static_cast<uint8_t>(state.minFilter);
	key.mipFilter = static_cast<uint8_t>(state.mipFilter);
	key.mipDisable = state.mipDisable ? 1u : 0u;
	key.anisotropic = state.anisotropic ? 1u : 0u;
	key.maxMipLevel = static_cast<uint8_t>((std::min)(state.maxMipLevel, 255u));
	key.maxAnisotropy = static_cast<uint8_t>((std::min)(state.maxAnisotropy, 255u));
	key.mipLodBiasBits = floatToBits(state.mipLodBias);
	key.borderColor = state.borderColor;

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
	if (state.addressU == RHI::GfxAddressMode::Border || state.addressV == RHI::GfxAddressMode::Border)
	{
		const float borderRgba[4] = {
			static_cast<float>((state.borderColor >> 16) & 0xffu) / 255.0f,
			static_cast<float>((state.borderColor >> 8) & 0xffu) / 255.0f,
			static_cast<float>(state.borderColor & 0xffu) / 255.0f,
			static_cast<float>((state.borderColor >> 24) & 0xffu) / 255.0f
		};
		m_gl.SamplerParameterfv(samplerId, kGL_TEXTURE_BORDER_COLOR, borderRgba);
	}

	const bool linearMag = state.anisotropic || state.magFilter == RHI::GfxFilterMode::Linear;
	const bool linearMin = state.anisotropic || state.minFilter == RHI::GfxFilterMode::Linear;
	GLint minFilter = kGL_NEAREST;
	if (state.mipDisable)
	{
		// Keep mipmap filter active so GL_TEXTURE_MIN_LOD/MAX_LOD clamping is respected when maxMipLevel > 0
		minFilter = linearMin ? static_cast<GLint>(kGL_LINEAR_MIPMAP_NEAREST) : static_cast<GLint>(kGL_NEAREST_MIPMAP_NEAREST);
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
	m_gl.SamplerParameterf(samplerId, kGL_TEXTURE_LOD_BIAS, state.mipLodBias);

	if (m_caps.hasAnisotropy)
	{
		const float requestedAniso = state.anisotropic ? static_cast<float>(state.maxAnisotropy) : 1.0f;
		const float clampedAniso = std::clamp(requestedAniso, 1.0f, (std::max)(1.0f, m_caps.maxAnisotropy));
		m_gl.SamplerParameterf(samplerId, kGL_TEXTURE_MAX_ANISOTROPY_EXT, clampedAniso);
	}

	m_samplers.emplace(key, samplerId);
	return samplerId;
}

void OpenGLBackend::uploadRingUbo(
	GLuint ubo,
	uint8_t *mappedBase,
	uint32_t bindingIndex,
	size_t ringSize,
	size_t &offset,
	const void *data,
	size_t size)
{
	const size_t align = m_uboAlignment ? m_uboAlignment : 256u;
	const size_t stride = ((size + align - 1u) / align) * align;

	if (m_usePersistentRings && mappedBase)
	{
		if (offset + stride > ringSize)
		{
			if (m_gl.FenceSync && m_gl.DeleteSync)
			{
				GLsync sync = m_gl.FenceSync(kGL_SYNC_GPU_COMMANDS_COMPLETE, 0u);
				waitForSync(sync);
				m_gl.DeleteSync(sync);
			}
			offset = 0u;
		}
		const size_t baseOffset = static_cast<size_t>(m_ringFrameIndex) * ringSize + offset;
		std::memcpy(mappedBase + baseOffset, data, size);
		m_gl.BindBufferRange(
			kGL_UNIFORM_BUFFER,
			bindingIndex,
			ubo,
			static_cast<GLintptr>(baseOffset),
			static_cast<GLsizeiptr>(size));
		offset += stride;
		return;
	}

	m_gl.BindBuffer(kGL_UNIFORM_BUFFER, ubo);
	if (offset + stride > ringSize)
	{
		m_gl.BufferData(kGL_UNIFORM_BUFFER, static_cast<GLsizeiptr>(ringSize), nullptr, kGL_STREAM_DRAW);
		offset = 0u;
	}

	void *mapped = m_gl.MapBufferRange(
		kGL_UNIFORM_BUFFER,
		static_cast<GLintptr>(offset),
		static_cast<GLsizeiptr>(size),
		kGL_MAP_WRITE_BIT | kGL_MAP_UNSYNCHRONIZED_BIT);
	if (mapped)
	{
		std::memcpy(mapped, data, size);
		m_gl.UnmapBuffer(kGL_UNIFORM_BUFFER);
	}
	else
	{
		m_gl.BufferSubData(kGL_UNIFORM_BUFFER, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size), data);
	}

	m_gl.BindBufferRange(
		kGL_UNIFORM_BUFFER,
		bindingIndex,
		ubo,
		static_cast<GLintptr>(offset),
		static_cast<GLsizeiptr>(size));
	offset += stride;
}

void OpenGLBackend::applyPipelineAndBindings(
	const RHI::GfxPipelineState &pipeline,
	const RHI::GfxDrawBindings &bindings,
	bool forceGammaDisable)
{
	const bool resetAll = !m_stateCacheValid;

	if (resetAll || pipeline.alphaBlendEnable != m_cachedPipeline.alphaBlendEnable)
	{
		if (pipeline.alphaBlendEnable)
		{
			m_gl.Enable(kGL_BLEND);
		}
		else
		{
			m_gl.Disable(kGL_BLEND);
		}
	}
	if (pipeline.alphaBlendEnable &&
		(resetAll || !m_cachedPipeline.alphaBlendEnable ||
		 pipeline.srcBlend != m_cachedPipeline.srcBlend ||
		 pipeline.dstBlend != m_cachedPipeline.dstBlend ||
		 pipeline.blendOp != m_cachedPipeline.blendOp))
	{
		m_gl.BlendFuncSeparate(
			toGLBlendFactorRgb(pipeline.srcBlend),
			toGLBlendFactorRgb(pipeline.dstBlend),
			toGLBlendFactorAlpha(pipeline.srcBlend),
			toGLBlendFactorAlpha(pipeline.dstBlend));
		m_gl.BlendEquation(toGLBlendOp(pipeline.blendOp));
	}

	if (resetAll || pipeline.colorWriteMask != m_cachedPipeline.colorWriteMask)
	{
		m_gl.ColorMask(
			(pipeline.colorWriteMask & RHI::GfxColorWrite_Red) ? kGL_TRUE : kGL_FALSE,
			(pipeline.colorWriteMask & RHI::GfxColorWrite_Green) ? kGL_TRUE : kGL_FALSE,
			(pipeline.colorWriteMask & RHI::GfxColorWrite_Blue) ? kGL_TRUE : kGL_FALSE,
			(pipeline.colorWriteMask & RHI::GfxColorWrite_Alpha) ? kGL_TRUE : kGL_FALSE);
	}

	// P0 fix: when depthTestEnable is false, disable GL_DEPTH_TEST and depth writes
	// so UI/HUD/skybox draws never corrupt depth when D3DRS_ZWRITEENABLE defaults to true.
	const bool effectiveDepthWrite = pipeline.depthTestEnable && pipeline.depthWriteEnable;
	const bool prevEffectiveDepthWrite = m_cachedPipeline.depthTestEnable && m_cachedPipeline.depthWriteEnable;
	if (resetAll || pipeline.depthTestEnable != m_cachedPipeline.depthTestEnable)
	{
		if (pipeline.depthTestEnable)
		{
			m_gl.Enable(kGL_DEPTH_TEST);
		}
		else
		{
			m_gl.Disable(kGL_DEPTH_TEST);
		}
	}
	if (pipeline.depthTestEnable &&
		(resetAll || !m_cachedPipeline.depthTestEnable || pipeline.depthFunc != m_cachedPipeline.depthFunc))
	{
		m_gl.DepthFunc(toGLCompareFunc(pipeline.depthFunc));
	}
	if (resetAll || effectiveDepthWrite != prevEffectiveDepthWrite)
	{
		m_gl.DepthMask(effectiveDepthWrite ? kGL_TRUE : kGL_FALSE);
	}

	const GLenum frontFace = m_activeOffscreen ? kGL_CCW : kGL_CW;
	if (resetAll || pipeline.cullMode != m_cachedPipeline.cullMode)
	{
		if (pipeline.cullMode == RHI::GfxCullMode::None)
		{
			m_gl.Disable(kGL_CULL_FACE);
		}
		else
		{
			m_gl.Enable(kGL_CULL_FACE);
			m_gl.CullFace(pipeline.cullMode == RHI::GfxCullMode::Front ? kGL_FRONT : kGL_BACK);
		}
	}
	if (pipeline.cullMode != RHI::GfxCullMode::None && (resetAll || frontFace != m_cachedFrontFace || m_cachedPipeline.cullMode == RHI::GfxCullMode::None))
	{
		m_gl.FrontFace(frontFace);
		m_cachedFrontFace = frontFace;
	}

	if (resetAll || pipeline.fillMode != m_cachedPipeline.fillMode)
	{
		m_gl.PolygonMode(kGL_FRONT_AND_BACK, toGLFillMode(pipeline.fillMode));
	}

	if (resetAll || pipeline.zBias != m_cachedPipeline.zBias)
	{
		if (pipeline.zBias > 0)
		{
			m_gl.Enable(kGL_POLYGON_OFFSET_FILL);
			m_gl.PolygonOffset(0.0f, -static_cast<float>(pipeline.zBias) * 2.0f);
		}
		else
		{
			m_gl.Disable(kGL_POLYGON_OFFSET_FILL);
		}
	}

	if (resetAll || pipeline.clipPlaneMask != m_cachedPipeline.clipPlaneMask)
	{
		for (uint32_t p = 0u; p < 6u; ++p)
		{
			if ((pipeline.clipPlaneMask & (1u << p)) != 0u)
			{
				m_gl.Enable(kGL_CLIP_DISTANCE0 + p);
			}
			else
			{
				m_gl.Disable(kGL_CLIP_DISTANCE0 + p);
			}
		}
	}

	if (resetAll || pipeline.stencilEnable != m_cachedPipeline.stencilEnable)
	{
		if (pipeline.stencilEnable)
		{
			m_gl.Enable(kGL_STENCIL_TEST);
		}
		else
		{
			m_gl.Disable(kGL_STENCIL_TEST);
			m_gl.StencilMask(0u);
		}
	}
	if (pipeline.stencilEnable)
	{
		if (resetAll || !m_cachedPipeline.stencilEnable ||
			pipeline.stencilFunc != m_cachedPipeline.stencilFunc ||
			pipeline.stencilRef != m_cachedPipeline.stencilRef ||
			pipeline.stencilReadMask != m_cachedPipeline.stencilReadMask)
		{
			m_gl.StencilFunc(toGLCompareFunc(pipeline.stencilFunc), static_cast<GLint>(pipeline.stencilRef & 0xffu), pipeline.stencilReadMask & 0xffu);
		}
		if (resetAll || !m_cachedPipeline.stencilEnable ||
			pipeline.stencilFail != m_cachedPipeline.stencilFail ||
			pipeline.stencilDepthFail != m_cachedPipeline.stencilDepthFail ||
			pipeline.stencilPass != m_cachedPipeline.stencilPass)
		{
			m_gl.StencilOp(toGLStencilOp(pipeline.stencilFail), toGLStencilOp(pipeline.stencilDepthFail), toGLStencilOp(pipeline.stencilPass));
		}
		if (resetAll || !m_cachedPipeline.stencilEnable || pipeline.stencilWriteMask != m_cachedPipeline.stencilWriteMask)
		{
			m_gl.StencilMask(pipeline.stencilWriteMask & 0xffu);
		}
	}

	m_cachedPipeline = pipeline;
	m_stateCacheValid = true;

	for (uint32_t stage = 0u; stage < 4u; ++stage)
	{
		GLuint texId = m_whiteTexture;
		GLuint samplerId = m_defaultSampler;
		if (bindings.textures[stage] != RHI::kInvalidTexture)
		{
			GLTextureResource *tex = findTexture(bindings.textures[stage]);
			if (tex && tex->id)
			{
				texId = tex->id;
				samplerId = getOrCreateSampler(bindings.samplers[stage]);
			}
		}
		if (m_boundTextures[stage] != texId)
		{
			if (m_activeTexUnit != stage)
			{
				m_gl.ActiveTexture(kGL_TEXTURE0 + stage);
				m_activeTexUnit = stage;
			}
			m_gl.BindTexture(kGL_TEXTURE_2D, texId);
			m_boundTextures[stage] = texId;
		}
		if (m_boundSamplers[stage] != samplerId)
		{
			m_gl.BindSampler(stage, samplerId);
			m_boundSamplers[stage] = samplerId;
		}
	}

	const bool useGamma = m_gammaEnabled && !forceGammaDisable;
	const GLuint gammaTex = useGamma ? m_gammaTexture : m_whiteTexture;
	if (m_boundTextures[4] != gammaTex)
	{
		if (m_activeTexUnit != 4u)
		{
			m_gl.ActiveTexture(kGL_TEXTURE0 + 4u);
			m_activeTexUnit = 4u;
		}
		m_gl.BindTexture(kGL_TEXTURE_2D, gammaTex);
		m_boundTextures[4] = gammaTex;
	}

	const bool combinerVersionHit = (m_hasLastCombinerBlock &&
		bindings.combinerVersion != 0u &&
		bindings.combinerVersion == m_lastCombinerVersion &&
		useGamma == m_lastCombinerGamma);
	if (!combinerVersionHit)
	{
		const GLCombinerUniformBlock combinerBlock = packGLCombinerUniformBlock(bindings, useGamma);
		if (!m_hasLastCombinerBlock ||
			std::memcmp(&combinerBlock, &m_lastCombinerBlock, sizeof(combinerBlock)) != 0)
		{
			uploadRingUbo(
				m_combinerUBO,
				m_combinerUboMapped,
				1u,
				kCombinerUboRingBytes,
				m_combinerUboOffset,
				&combinerBlock,
				sizeof(combinerBlock));
			m_lastCombinerBlock = combinerBlock;
			m_hasLastCombinerBlock = true;
		}
		m_lastCombinerVersion = bindings.combinerVersion;
		m_lastCombinerGamma = useGamma;
	}

	if (bindings.pixelShader != RHI::kInvalidPixelShader)
	{
		GLPsConstantsBlock psBlock;
		std::memcpy(psBlock.constants, bindings.pixelShaderConstants.data(), sizeof(psBlock.constants));
		if (!m_hasLastPsConstBlock ||
			std::memcmp(&psBlock, &m_lastPsConstBlock, sizeof(psBlock)) != 0)
		{
			uploadRingUbo(
				m_psConstUBO,
				m_psConstUboMapped,
				3u,
				kPsConstUboRingBytes,
				m_psConstUboOffset,
				&psBlock,
				sizeof(psBlock));
			m_lastPsConstBlock = psBlock;
			m_hasLastPsConstBlock = true;
		}
	}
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
	ensureCurrentContext();

	applyPipelineAndBindings(pipeline, bindings);

	// GeneralsX @performance Mr. Meeseeks 27/12/2026 Select specialized combiner variant for canonical draws.
	const uint8_t combinerVariant = RHI::selectCombinerVariant(bindings, m_gammaEnabled, false);
	GLint progFlipYLoc = m_shaders.canonicalFlipYLoc;
	float *progLastFlipY = &m_lastCanonicalFlipY;
	GLuint prog = getOrCreateCanonicalVariantProgram(combinerVariant, progFlipYLoc, progLastFlipY);
	GLCustomProgramEntry *customProgEntry = nullptr;
	if (bindings.pixelShader != RHI::kInvalidPixelShader)
	{
		const auto psIt = m_pixelShaders.find(bindings.pixelShader);
		if (psIt != m_pixelShaders.end() && psIt->second.fragShader)
		{
			const uint64_t key = makeProgramKey(0xFFFFFFFFu, bindings.pixelShader);
			const auto cached = m_customPrograms.find(key);
			if (cached != m_customPrograms.end())
			{
				customProgEntry = &cached->second;
				prog = cached->second.program;
			}
			else
			{
				std::string err;
				GLuint linked = linkGLProgramPair(m_gl, m_shaders.canonicalVert, psIt->second.fragShader, "CanonicalCustomPS", err);
				if (linked)
				{
					const GLint flipYLoc = m_gl.GetUniformLocation(linked, "u_flipY");
					auto ins = m_customPrograms.emplace(key, GLCustomProgramEntry{ linked, flipYLoc, 0.0f });
					customProgEntry = &ins.first->second;
					prog = linked;
				}
			}
		}
	}

	if (m_boundProgram != prog)
	{
		m_gl.UseProgram(prog);
		m_boundProgram = prog;
	}
	const float wantedFlipY = m_activeOffscreen ? -1.0f : 1.0f;
	if (customProgEntry)
	{
		if (customProgEntry->flipYLoc >= 0 && customProgEntry->lastFlipY != wantedFlipY)
		{
			m_gl.Uniform1f(customProgEntry->flipYLoc, wantedFlipY);
			customProgEntry->lastFlipY = wantedFlipY;
		}
	}
	else if (progFlipYLoc >= 0 && progLastFlipY && *progLastFlipY != wantedFlipY)
	{
		m_gl.Uniform1f(progFlipYLoc, wantedFlipY);
		*progLastFlipY = wantedFlipY;
	}

	if (m_boundVAO != m_canonicalVAO)
	{
		m_gl.BindVertexArray(m_canonicalVAO);
		m_boundVAO = m_canonicalVAO;
	}

	const size_t vertexBytes = static_cast<size_t>(vertexCount) * sizeof(RHI::GfxCanonicalVertex);
	size_t firstVertex = 0u;
	if (m_usePersistentRings && m_canonicalVboMapped)
	{
		if (vertexBytes > m_canonicalVBOSize)
		{
			growPersistentCanonicalBuffer(false, vertexBytes);
		}
		else if (m_canonicalVertexCursor + vertexBytes > m_canonicalVBOSize)
		{
			if (m_gl.FenceSync && m_gl.DeleteSync)
			{
				GLsync sync = m_gl.FenceSync(kGL_SYNC_GPU_COMMANDS_COMPLETE, 0u);
				waitForSync(sync);
				m_gl.DeleteSync(sync);
			}
			m_canonicalVertexCursor = 0u;
		}
		if (m_canonicalVboMapped)
		{
			const size_t slotByteOffset = static_cast<size_t>(m_ringFrameIndex) * m_canonicalVBOSize + m_canonicalVertexCursor;
			std::memcpy(m_canonicalVboMapped + slotByteOffset, vertices, vertexBytes);
			firstVertex = slotByteOffset / sizeof(RHI::GfxCanonicalVertex);
			m_canonicalVertexCursor += vertexBytes;
		}
	}
	else
	{
		m_gl.BindBuffer(kGL_ARRAY_BUFFER, m_canonicalVBO);
		if (vertexBytes > m_canonicalVBOSize)
		{
			m_canonicalVBOSize = vertexBytes;
			m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_canonicalVBOSize), vertices, kGL_STREAM_DRAW);
			m_canonicalVertexCursor = vertexBytes;
			firstVertex = 0u;
		}
		else
		{
			if (m_canonicalVertexCursor + vertexBytes > m_canonicalVBOSize)
			{
				m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_canonicalVBOSize), nullptr, kGL_STREAM_DRAW);
				m_canonicalVertexCursor = 0u;
			}
			firstVertex = m_canonicalVertexCursor / sizeof(RHI::GfxCanonicalVertex);
			void *mapped = m_gl.MapBufferRange(
				kGL_ARRAY_BUFFER,
				static_cast<GLintptr>(m_canonicalVertexCursor),
				static_cast<GLsizeiptr>(vertexBytes),
				kGL_MAP_WRITE_BIT | kGL_MAP_UNSYNCHRONIZED_BIT);
			if (mapped)
			{
				std::memcpy(mapped, vertices, vertexBytes);
				m_gl.UnmapBuffer(kGL_ARRAY_BUFFER);
			}
			else
			{
				m_gl.BufferSubData(kGL_ARRAY_BUFFER, static_cast<GLintptr>(m_canonicalVertexCursor), static_cast<GLsizeiptr>(vertexBytes), vertices);
			}
			m_canonicalVertexCursor += vertexBytes;
		}
	}

	const GLenum mode = toGLPrimitiveTopology(pipeline.topology);
	if (indices && indexCount)
	{
		const size_t indexBytes = static_cast<size_t>(indexCount) * sizeof(uint32_t);
		size_t firstIndex = 0u;
		if (m_usePersistentRings && m_canonicalIboMapped)
		{
			if (indexBytes > m_canonicalIBOSize)
			{
				growPersistentCanonicalBuffer(true, indexBytes);
			}
			else if (m_canonicalIndexCursor + indexBytes > m_canonicalIBOSize)
			{
				if (m_gl.FenceSync && m_gl.DeleteSync)
				{
					GLsync sync = m_gl.FenceSync(kGL_SYNC_GPU_COMMANDS_COMPLETE, 0u);
					waitForSync(sync);
					m_gl.DeleteSync(sync);
				}
				m_canonicalIndexCursor = 0u;
			}
			if (m_canonicalIboMapped)
			{
				const size_t slotByteOffset = static_cast<size_t>(m_ringFrameIndex) * m_canonicalIBOSize + m_canonicalIndexCursor;
				std::memcpy(m_canonicalIboMapped + slotByteOffset, indices, indexBytes);
				firstIndex = slotByteOffset / sizeof(uint32_t);
				m_canonicalIndexCursor += indexBytes;
			}
		}
		else
		{
			m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, m_canonicalIBO);
			if (indexBytes > m_canonicalIBOSize)
			{
				m_canonicalIBOSize = indexBytes;
				m_gl.BufferData(kGL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_canonicalIBOSize), indices, kGL_STREAM_DRAW);
				m_canonicalIndexCursor = indexBytes;
				firstIndex = 0u;
			}
			else
			{
				if (m_canonicalIndexCursor + indexBytes > m_canonicalIBOSize)
				{
					m_gl.BufferData(kGL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_canonicalIBOSize), nullptr, kGL_STREAM_DRAW);
					m_canonicalIndexCursor = 0u;
				}
				firstIndex = m_canonicalIndexCursor / sizeof(uint32_t);
				void *mapped = m_gl.MapBufferRange(
					kGL_ELEMENT_ARRAY_BUFFER,
					static_cast<GLintptr>(m_canonicalIndexCursor),
					static_cast<GLsizeiptr>(indexBytes),
					kGL_MAP_WRITE_BIT | kGL_MAP_UNSYNCHRONIZED_BIT);
				if (mapped)
				{
					std::memcpy(mapped, indices, indexBytes);
					m_gl.UnmapBuffer(kGL_ELEMENT_ARRAY_BUFFER);
				}
				else
				{
					m_gl.BufferSubData(kGL_ELEMENT_ARRAY_BUFFER, static_cast<GLintptr>(m_canonicalIndexCursor), static_cast<GLsizeiptr>(indexBytes), indices);
				}
				m_canonicalIndexCursor += indexBytes;
			}
		}
		const uintptr_t idxOffset = firstIndex * sizeof(uint32_t);
		m_gl.DrawElementsBaseVertex(
			mode,
			static_cast<GLsizei>(indexCount),
			kGL_UNSIGNED_INT,
			reinterpret_cast<const void *>(idxOffset),
			static_cast<GLint>(firstVertex));
	}
	else
	{
		m_gl.DrawArrays(mode, static_cast<GLint>(firstVertex), static_cast<GLsizei>(vertexCount));
	}

	return true;
}

bool OpenGLBackend::drawGpuBuffers(const RHI::GfxGpuDrawDesc &draw)
{
	if (!m_deviceReady || draw.vertexBuffer == RHI::kInvalidBuffer)
	{
		return false;
	}
	GLBufferResource *vbRes = findBuffer(draw.vertexBuffer);
	if (!vbRes || !vbRes->id)
	{
		return false;
	}
	ensureCurrentContext();

	if (!draw.vertexUniforms)
	{
		return false;
	}
	const bool indexed = (draw.indexBuffer != RHI::kInvalidBuffer && draw.indexCount > 0u);
	GLuint ibId = 0;
	if (indexed)
	{
		GLBufferResource *ibRes = findBuffer(draw.indexBuffer);
		if (!ibRes || !ibRes->id)
		{
			return false;
		}
		ibId = ibRes->id;
	}

	applyPipelineAndBindings(draw.pipeline, draw.bindings);

	const float fbW = m_activeOffscreen
		? static_cast<float>(m_targetWidth)
		: static_cast<float>(m_cachedFbWidth > 0 ? m_cachedFbWidth : static_cast<int>(m_targetWidth));
	const float fbH = m_activeOffscreen
		? static_cast<float>(m_targetHeight)
		: static_cast<float>(m_cachedFbHeight > 0 ? m_cachedFbHeight : static_cast<int>(m_targetHeight));

	const bool usingCustomVs = (draw.vertexShader != RHI::kInvalidVertexShader &&
		m_vertexShaders.find(draw.vertexShader) != m_vertexShaders.end());

	if (usingCustomVs)
	{
		GLVsCustomConstantsBlock vsCustom;
		if (draw.vertexShaderConstants)
		{
			std::memcpy(vsCustom.constants, draw.vertexShaderConstants->data(), sizeof(vsCustom.constants));
		}
		std::memcpy(vsCustom.viewport, draw.vertexUniforms->viewport, sizeof(vsCustom.viewport));
		vsCustom.flags[0] = draw.vertexUniforms->fogEnable;
		vsCustom.extraParams[0] = m_activeOffscreen ? -1.0f : 1.0f;
		vsCustom.extraParams[1] = fbW;
		vsCustom.extraParams[2] = fbH;
		if (!m_hasLastVsCustomBlock ||
			std::memcmp(&vsCustom, &m_lastVsCustomBlock, sizeof(vsCustom)) != 0)
		{
			uploadRingUbo(
				m_vsCustomUBO,
				m_vsCustomUboMapped,
				2u,
				kVsCustomUboRingBytes,
				m_vsCustomUboOffset,
				&vsCustom,
				sizeof(vsCustom));
			m_lastVsCustomBlock = vsCustom;
			m_hasLastVsCustomBlock = true;
		}
	}
	else
	{
		const uint32_t fvfFlags = fvfFlagsFromLayout(draw.vertexLayout);
		const bool versionSkip = (m_hasLastVertexBlock &&
			draw.vertexUniforms->version != 0u &&
			draw.vertexUniforms->version == m_lastVertexUniformVersion &&
			fvfFlags == m_lastVertexFvfFlags &&
			m_activeOffscreen == m_lastVertexFlipY &&
			fbW == m_lastVertexFbW &&
			fbH == m_lastVertexFbH);
		if (!versionSkip)
		{
			const GLVertexUniformBlock vsBlock = packVertexUniformBlock(*draw.vertexUniforms, fvfFlags, m_activeOffscreen, fbW, fbH);
			if (!m_hasLastVertexBlock || std::memcmp(&vsBlock, &m_lastVertexBlock, sizeof(vsBlock)) != 0)
			{
				uploadRingUbo(
					m_vertexUBO,
					m_vertexUboMapped,
					0u,
					kVertexUboRingBytes,
					m_vertexUboOffset,
					&vsBlock,
					sizeof(vsBlock));
				m_lastVertexBlock = vsBlock;
				m_hasLastVertexBlock = true;
			}
			m_lastVertexUniformVersion = draw.vertexUniforms->version;
			m_lastVertexFvfFlags = fvfFlags;
			m_lastVertexFlipY = m_activeOffscreen;
			m_lastVertexFbW = fbW;
			m_lastVertexFbH = fbH;
		}
	}

	const bool instanced = (!usingCustomVs &&
		draw.instanceData != nullptr &&
		draw.instanceCount > 1u &&
		m_shaders.ffpInstancedProgram != 0u &&
		m_gl.VertexAttribDivisor != nullptr &&
		m_gl.DrawElementsInstancedBaseVertex != nullptr);

	// GeneralsX @performance Mr. Meeseeks 27/12/2026 Select specialized combiner variant for FFP/instanced draws.
	const GLuint targetProgram = getOrCreateProgram(
		usingCustomVs ? draw.vertexShader : RHI::kInvalidVertexShader,
		draw.bindings.pixelShader,
		instanced ? 1u : 0u,
		RHI::selectCombinerVariant(draw.bindings, m_gammaEnabled, false));
	if (m_boundProgram != targetProgram)
	{
		m_gl.UseProgram(targetProgram);
		m_boundProgram = targetProgram;
	}

	const GLuint vbId = vbRes->id;
	if (usingCustomVs)
	{
		if (m_boundVAO != m_customVsVAO)
		{
			m_gl.BindVertexArray(m_customVsVAO);
			m_boundVAO = m_customVsVAO;
		}
		const auto vsIt = m_vertexShaders.find(draw.vertexShader);
		const uint32_t strideBytes = draw.vertexLayout.stride ? draw.vertexLayout.stride : 16u;
		if (!m_customVsAttribsValid ||
			m_boundCustomVB != vbId ||
			m_boundCustomOffset != draw.vertexOffsetBytes ||
			m_boundCustomVsHandle != draw.vertexShader ||
			m_boundCustomStride != strideBytes)
		{
			m_gl.BindBuffer(kGL_ARRAY_BUFFER, vbId);
			m_boundCustomVB = vbId;
			std::array<bool, 16> enabledAttrs = {};
			for (const GLVsInputElement &el : vsIt->second.inputs)
			{
				if (el.semanticIndex >= enabledAttrs.size())
				{
					continue;
				}
				enabledAttrs[el.semanticIndex] = true;
				m_gl.EnableVertexAttribArray(el.semanticIndex);
				GLint compCount = 4;
				GLenum glType = kGL_FLOAT;
				GLboolean norm = kGL_FALSE;
				switch (el.dataType)
				{
					case 0u: compCount = 1; glType = kGL_FLOAT; break;
					case 1u: compCount = 2; glType = kGL_FLOAT; break;
					case 2u: compCount = 3; glType = kGL_FLOAT; break;
					case 3u: compCount = 4; glType = kGL_FLOAT; break;
					case 4u: compCount = 4; glType = kGL_UNSIGNED_BYTE; norm = kGL_TRUE; break;
					case 5u: compCount = 4; glType = kGL_UNSIGNED_BYTE; norm = kGL_FALSE; break;
					case 6u: compCount = 2; glType = kGL_SHORT; norm = kGL_FALSE; break;
					case 7u: compCount = 4; glType = kGL_SHORT; norm = kGL_FALSE; break;
					default: break;
				}
				m_gl.VertexAttribPointer(
					el.semanticIndex,
					compCount,
					glType,
					norm,
					static_cast<GLsizei>(strideBytes),
					reinterpret_cast<const void *>(static_cast<uintptr_t>(draw.vertexOffsetBytes + el.offset)));
			}
			for (uint32_t loc = 0u; loc < enabledAttrs.size(); ++loc)
			{
				if (!enabledAttrs[loc])
				{
					m_gl.DisableVertexAttribArray(loc);
				}
			}
			m_boundCustomOffset = draw.vertexOffsetBytes;
			m_boundCustomVsHandle = draw.vertexShader;
			m_boundCustomStride = strideBytes;
			m_customVsAttribsValid = true;
		}
		if (indexed && m_boundCustomIB != ibId)
		{
			m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, ibId);
			m_boundCustomIB = ibId;
		}
	}
	else if (instanced)
	{
		const size_t instBytes = static_cast<size_t>(draw.instanceCount) * sizeof(RHI::GfxRigidInstanceData);
		size_t instByteOffset = 0u;
		if (m_usePersistentRings && m_instanceVboMapped)
		{
			if (m_instanceCursor + instBytes > m_instanceVBOSize)
			{
				// Never wrap within an in-flight persistent frame slice; fall back to scalar draws.
				return false;
			}
			instByteOffset = static_cast<size_t>(m_ringFrameIndex) * m_instanceVBOSize + m_instanceCursor;
			std::memcpy(m_instanceVboMapped + instByteOffset, draw.instanceData, instBytes);
			m_instanceCursor += instBytes;
		}
		else
		{
			m_gl.BindBuffer(kGL_ARRAY_BUFFER, m_instanceVBO);
			if (instBytes > m_instanceVBOSize)
			{
				if (m_usePersistentRings && m_instanceVboMapped)
				{
					// Cannot grow immutable buffer safely mid-frame; fall back to scalar draws.
					return false;
				}
				m_instanceVBOSize = instBytes;
				m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_instanceVBOSize), draw.instanceData, kGL_STREAM_DRAW);
				m_instanceCursor = instBytes;
				instByteOffset = 0u;
			}
			else
			{
				if (m_instanceCursor + instBytes > m_instanceVBOSize)
				{
					m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_instanceVBOSize), nullptr, kGL_STREAM_DRAW);
					m_instanceCursor = 0u;
				}
				instByteOffset = m_instanceCursor;
				m_gl.BufferSubData(kGL_ARRAY_BUFFER, static_cast<GLintptr>(instByteOffset), static_cast<GLsizeiptr>(instBytes), draw.instanceData);
				m_instanceCursor += instBytes;
			}
		}

		if (m_boundVAO != m_ffpInstancedVAO)
		{
			m_gl.BindVertexArray(m_ffpInstancedVAO);
			m_boundVAO = m_ffpInstancedVAO;
		}

		if (!m_instFfpAttribsValid ||
			m_boundInstFfpVB != vbId ||
			m_boundInstFfpOffset != draw.vertexOffsetBytes ||
			!vertexLayoutsEqual(m_boundInstFfpLayout, draw.vertexLayout))
		{
			m_gl.BindBuffer(kGL_ARRAY_BUFFER, vbId);
			m_boundInstFfpVB = vbId;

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
				m_gl.VertexAttribDivisor(loc, 0u);
			}

			for (uint32_t loc = 0u; loc < enabledAttrs.size(); ++loc)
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

			m_boundInstFfpOffset = draw.vertexOffsetBytes;
			m_boundInstFfpLayout = draw.vertexLayout;
			m_instFfpAttribsValid = true;
		}

		m_gl.BindBuffer(kGL_ARRAY_BUFFER, m_instanceVBO);
		const GLsizei instStride = static_cast<GLsizei>(sizeof(RHI::GfxRigidInstanceData));
		for (uint32_t r = 0u; r < 3u; ++r)
		{
			const GLuint loc = 8u + r;
			m_gl.EnableVertexAttribArray(loc);
			m_gl.VertexAttribPointer(
				loc,
				4,
				kGL_FLOAT,
				kGL_FALSE,
				instStride,
				reinterpret_cast<const void *>(static_cast<uintptr_t>(instByteOffset + r * 16u)));
			m_gl.VertexAttribDivisor(loc, 1u);
		}

		if (indexed && m_boundInstFfpIB != ibId)
		{
			m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, ibId);
			m_boundInstFfpIB = ibId;
		}
	}
	else
	{
		if (m_boundVAO != m_ffpVAO)
		{
			m_gl.BindVertexArray(m_ffpVAO);
			m_boundVAO = m_ffpVAO;
		}

		if (!m_ffpAttribsValid ||
			m_boundFfpVB != vbId ||
			m_boundFfpOffset != draw.vertexOffsetBytes ||
			!vertexLayoutsEqual(m_boundFfpLayout, draw.vertexLayout))
		{
			m_gl.BindBuffer(kGL_ARRAY_BUFFER, vbId);
			m_boundFfpVB = vbId;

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

			for (uint32_t loc = 0u; loc < enabledAttrs.size(); ++loc)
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

			m_boundFfpOffset = draw.vertexOffsetBytes;
			m_boundFfpLayout = draw.vertexLayout;
			m_ffpAttribsValid = true;
		}

		if (indexed && m_boundFfpIB != ibId)
		{
			m_gl.BindBuffer(kGL_ELEMENT_ARRAY_BUFFER, ibId);
			m_boundFfpIB = ibId;
		}
	}

	const GLenum mode = toGLPrimitiveTopology(draw.pipeline.topology);
	if (indexed)
	{
		const GLenum idxType = (draw.indexFormat == RHI::GfxIndexFormat::UInt32) ? kGL_UNSIGNED_INT : kGL_UNSIGNED_SHORT;
		const size_t idxSize = (draw.indexFormat == RHI::GfxIndexFormat::UInt32) ? 4u : 2u;
		const uintptr_t idxOffset = static_cast<uintptr_t>(draw.indexStart) * idxSize;
		if (instanced)
		{
			if (draw.baseVertex != 0)
			{
				m_gl.DrawElementsInstancedBaseVertex(mode, static_cast<GLsizei>(draw.indexCount), idxType,
					reinterpret_cast<const void *>(idxOffset), static_cast<GLsizei>(draw.instanceCount), static_cast<GLint>(draw.baseVertex));
			}
			else if (m_gl.DrawElementsInstanced)
			{
				m_gl.DrawElementsInstanced(mode, static_cast<GLsizei>(draw.indexCount), idxType,
					reinterpret_cast<const void *>(idxOffset), static_cast<GLsizei>(draw.instanceCount));
			}
			else
			{
				m_gl.DrawElementsInstancedBaseVertex(mode, static_cast<GLsizei>(draw.indexCount), idxType,
					reinterpret_cast<const void *>(idxOffset), static_cast<GLsizei>(draw.instanceCount), 0);
			}
		}
		else if (draw.baseVertex != 0)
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
	else if (instanced && m_gl.DrawArraysInstanced)
	{
		m_gl.DrawArraysInstanced(mode, 0, static_cast<GLsizei>(draw.vertexCount), static_cast<GLsizei>(draw.instanceCount));
	}
	else
	{
		m_gl.DrawArrays(mode, 0, static_cast<GLsizei>(draw.vertexCount));
	}

	return true;
}

// GeneralsX @performance Mr. Meeseeks 26/12/2026 Wave 6.3 GPU billboard particle expansion for OpenGL 3.3 Core.
bool OpenGLBackend::drawGpuBillboards(const RHI::GfxBillboardDrawDesc &draw)
{
	if (!m_deviceReady || !m_shaders.ffpBillboardProgram ||
		!m_gl.VertexAttribDivisor || !m_gl.DrawArraysInstanced ||
		!draw.instances || draw.instanceCount == 0u || !draw.vertexUniforms)
	{
		return false;
	}
	ensureCurrentContext();

	const size_t instBytes = static_cast<size_t>(draw.instanceCount) * sizeof(RHI::GfxBillboardInstanceData);
	size_t instByteOffset = 0u;
	if (m_usePersistentRings && m_instanceVboMapped)
	{
		if (m_instanceCursor + instBytes > m_instanceVBOSize)
		{
			// Never wrap within an in-flight persistent frame slice; fall back to CPU path.
			return false;
		}
		instByteOffset = static_cast<size_t>(m_ringFrameIndex) * m_instanceVBOSize + m_instanceCursor;
		std::memcpy(m_instanceVboMapped + instByteOffset, draw.instances, instBytes);
		m_instanceCursor += instBytes;
	}
	else
	{
		m_gl.BindBuffer(kGL_ARRAY_BUFFER, m_instanceVBO);
		if (instBytes > m_instanceVBOSize)
		{
			m_instanceVBOSize = instBytes;
			m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_instanceVBOSize), draw.instances, kGL_STREAM_DRAW);
			m_instanceCursor = instBytes;
			instByteOffset = 0u;
		}
		else
		{
			if (m_instanceCursor + instBytes > m_instanceVBOSize)
			{
				m_gl.BufferData(kGL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m_instanceVBOSize), nullptr, kGL_STREAM_DRAW);
				m_instanceCursor = 0u;
			}
			instByteOffset = m_instanceCursor;
			m_gl.BufferSubData(kGL_ARRAY_BUFFER, static_cast<GLintptr>(instByteOffset), static_cast<GLsizeiptr>(instBytes), draw.instances);
			m_instanceCursor += instBytes;
		}
	}

	applyPipelineAndBindings(draw.pipeline, draw.bindings);

	const float fbW = m_activeOffscreen
		? static_cast<float>(m_targetWidth)
		: static_cast<float>(m_cachedFbWidth > 0 ? m_cachedFbWidth : static_cast<int>(m_targetWidth));
	const float fbH = m_activeOffscreen
		? static_cast<float>(m_targetHeight)
		: static_cast<float>(m_cachedFbHeight > 0 ? m_cachedFbHeight : static_cast<int>(m_targetHeight));
	constexpr uint32_t kBillboardFvfFlags = 4u; // kGLFvfFlag_HasDiffuse
	const bool versionSkip = (m_hasLastVertexBlock &&
		draw.vertexUniforms->version != 0u &&
		draw.vertexUniforms->version == m_lastVertexUniformVersion &&
		kBillboardFvfFlags == m_lastVertexFvfFlags &&
		m_activeOffscreen == m_lastVertexFlipY &&
		fbW == m_lastVertexFbW &&
		fbH == m_lastVertexFbH);
	if (!versionSkip)
	{
		const GLVertexUniformBlock vsBlock = packVertexUniformBlock(*draw.vertexUniforms, kBillboardFvfFlags, m_activeOffscreen, fbW, fbH);
		if (!m_hasLastVertexBlock || std::memcmp(&vsBlock, &m_lastVertexBlock, sizeof(vsBlock)) != 0)
		{
			uploadRingUbo(
				m_vertexUBO,
				m_vertexUboMapped,
				0u,
				kVertexUboRingBytes,
				m_vertexUboOffset,
				&vsBlock,
				sizeof(vsBlock));
			m_lastVertexBlock = vsBlock;
			m_hasLastVertexBlock = true;
		}
		m_lastVertexUniformVersion = draw.vertexUniforms->version;
		m_lastVertexFvfFlags = kBillboardFvfFlags;
		m_lastVertexFlipY = m_activeOffscreen;
		m_lastVertexFbW = fbW;
		m_lastVertexFbH = fbH;
	}

	// GeneralsX @performance Mr. Meeseeks 27/12/2026 Select specialized combiner variant for GPU billboard draws.
	const GLuint targetProgram = getOrCreateProgram(
		RHI::kInvalidVertexShader,
		draw.bindings.pixelShader,
		2u,
		RHI::selectCombinerVariant(draw.bindings, m_gammaEnabled, false));
	if (m_boundProgram != targetProgram)
	{
		m_gl.UseProgram(targetProgram);
		m_boundProgram = targetProgram;
	}

	if (m_boundVAO != m_ffpBillboardVAO)
	{
		m_gl.BindVertexArray(m_ffpBillboardVAO);
		m_boundVAO = m_ffpBillboardVAO;
	}

	m_gl.BindBuffer(kGL_ARRAY_BUFFER, m_instanceVBO);
	const GLsizei instStride = static_cast<GLsizei>(sizeof(RHI::GfxBillboardInstanceData));
	m_gl.EnableVertexAttribArray(0);
	m_gl.VertexAttribPointer(0, 3, kGL_FLOAT, kGL_FALSE, instStride, reinterpret_cast<const void *>(static_cast<uintptr_t>(instByteOffset + 0u)));
	m_gl.VertexAttribDivisor(0, 1u);
	m_gl.EnableVertexAttribArray(1);
	m_gl.VertexAttribPointer(1, 4, kGL_UNSIGNED_BYTE, kGL_TRUE, instStride, reinterpret_cast<const void *>(static_cast<uintptr_t>(instByteOffset + 12u)));
	m_gl.VertexAttribDivisor(1, 1u);
	m_gl.EnableVertexAttribArray(2);
	m_gl.VertexAttribPointer(2, 4, kGL_FLOAT, kGL_FALSE, instStride, reinterpret_cast<const void *>(static_cast<uintptr_t>(instByteOffset + 16u)));
	m_gl.VertexAttribDivisor(2, 1u);
	m_gl.EnableVertexAttribArray(3);
	m_gl.VertexAttribPointer(3, 4, kGL_FLOAT, kGL_FALSE, instStride, reinterpret_cast<const void *>(static_cast<uintptr_t>(instByteOffset + 32u)));
	m_gl.VertexAttribDivisor(3, 1u);

	m_gl.DrawArraysInstanced(kGL_TRIANGLES, 0, 6, static_cast<GLsizei>(draw.instanceCount));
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
	ensureCurrentContext();
	resolveMsaaBackbufferIfNeeded();

	// GeneralsX @feature Mr. Meeseeks 29/12/2026 End and poll GPU timer queries in submission order
	if (m_gpuTimerFrameOpen && m_gl.EndQuery)
	{
		m_gl.EndQuery(kGL_TIME_ELAPSED);
		m_gpuTimerSeq[m_gpuTimerWriteIdx] = m_nextGpuTimerSeq++;
		m_gpuTimerActive[m_gpuTimerWriteIdx] = true;
		m_gpuTimerFrameOpen = false;
		m_gpuTimerWriteIdx = (m_gpuTimerWriteIdx + 1u) % kGpuTimerSlots;
	}
	if (m_gl.GetQueryObjectuiv && m_gl.GetQueryObjectui64v)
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
			m_gl.GetQueryObjectuiv(m_gpuTimerQueries[i], kGL_QUERY_RESULT_AVAILABLE, &available);
			if (available != 0u)
			{
				GLuint64 elapsedNs = 0u;
				m_gl.GetQueryObjectui64v(m_gpuTimerQueries[i], kGL_QUERY_RESULT, &elapsedNs);
				if (elapsedNs > 0u && elapsedNs < 10000000000ull && m_gpuTimerSeq[i] > newestSeq)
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

	const bool swapped = SDL_GL_SwapWindow(m_window);
	refreshFramebufferPixelSize();

	if (m_boundVAO != 0u)
	{
		m_gl.BindVertexArray(0);
		m_boundVAO = 0u;
	}

	if (m_usePersistentRings)
	{
		// GeneralsX @performance Mr. Meeseeks 25/12/2026 Fence current ring slice and advance to next pre-mapped slice without orphaning
		if (m_ringFences[m_ringFrameIndex])
		{
			m_gl.DeleteSync(m_ringFences[m_ringFrameIndex]);
			m_ringFences[m_ringFrameIndex] = nullptr;
		}
		m_ringFences[m_ringFrameIndex] = m_gl.FenceSync(kGL_SYNC_GPU_COMMANDS_COMPLETE, 0u);
		m_ringFrameIndex = (m_ringFrameIndex + 1u) % kPersistentRingFrames;
		if (m_ringFences[m_ringFrameIndex])
		{
			waitForSync(m_ringFences[m_ringFrameIndex]);
			m_gl.DeleteSync(m_ringFences[m_ringFrameIndex]);
			m_ringFences[m_ringFrameIndex] = nullptr;
		}
		m_vertexUboOffset = 0u;
		m_combinerUboOffset = 0u;
		m_vsCustomUboOffset = 0u;
		m_psConstUboOffset = 0u;
		m_canonicalVertexCursor = 0u;
		m_canonicalIndexCursor = 0u;
		m_instanceCursor = 0u;
	}
	m_hasLastVertexBlock = false;
	m_hasLastCombinerBlock = false;
	m_lastCombinerVersion = 0u;
	m_hasLastPsConstBlock = false;
	m_hasLastVsCustomBlock = false;
	m_lastVertexUniformVersion = 0u;
	m_fbSizeRefreshedThisFrame = false;

	return swapped;
#else
	return false;
#endif
}

uint64_t OpenGLBackend::queryLastGpuFrameTimeNs() const
{
	return m_lastGpuFrameTimeNs;
}

uint64_t OpenGLBackend::queryLastGpuFrameSample(uint64_t *outSeq) const
{
	if (outSeq) *outSeq = m_lastGpuFrameSeq;
	return m_lastGpuFrameTimeNs;
}

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
