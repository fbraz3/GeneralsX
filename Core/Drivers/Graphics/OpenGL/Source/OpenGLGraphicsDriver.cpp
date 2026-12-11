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
//  OpenGLGraphicsDriver.cpp
//  Native OpenGL 3.3 Core graphics driver descriptor
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3A OpenGL 3.3 Core backend
//
////////////////////////////////////////////////////////////////////////////////

#include "OpenGLGraphicsDriver.h"

#include "GraphicsDriver/Common/D3D8Frontend.h"
#include "OpenGLBackend.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#include <memory>
#include <string>

namespace GeneralsX
{
namespace Graphics
{
namespace OpenGL
{
namespace
{

std::string s_lastError;

const char *getLastErrorImpl()
{
	return s_lastError.c_str();
}

uint32_t getWindowFlags()
{
#ifdef SAGE_USE_SDL3
	return static_cast<uint32_t>(
		SDL_WINDOW_OPENGL |
		SDL_WINDOW_RESIZABLE |
		SDL_WINDOW_HIDDEN |
		SDL_WINDOW_HIGH_PIXEL_DENSITY);
#else
	return 0u;
#endif
}

bool probeImpl(char *reasonBuffer, size_t reasonSize)
{
	return probeOpenGLSupport(reasonBuffer, reasonSize);
}

bool preInit()
{
#ifdef SAGE_USE_SDL3
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
	SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
	return true;
#else
	s_lastError = "OpenGL graphics driver requires SAGE_USE_SDL3=ON";
	return false;
#endif
}

bool canSubmitFrameImpl()
{
	return OpenGLBackend::canSubmitFrameActive();
}

::IDirect3D8 *createDirect3D8Impl(uint32_t)
{
	s_lastError.clear();
	auto backend = std::make_unique<OpenGLBackend>(&s_lastError);
	::IDirect3D8 *iface = Common::createD3D8Frontend(std::move(backend));
	if (!iface && s_lastError.empty())
	{
		s_lastError = "Failed to initialize OpenGL 3.3 Core graphics backend";
	}
	return iface;
}

} // namespace

const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::Linux | GraphicsPlatform::MacOS | GraphicsPlatform::Windows;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"OpenGLGraphicsDriver is only supported on Linux, macOS, and Windows");

	static const GraphicsDriverDescriptor kDescriptor = {
		"opengl",
		"gl",
		"OpenGL 3.3 (Core)",
		"OpenGL 3.3 Core Profile",
		kSupportedPlatforms,
		40,
		true,
		{
			true,  // supportsNativeMSAA
			false, // preferImmediatePresent
			true,  // needsHighPixelDensity
			true,  // allowsWindowResize
			true,  // supportsWindowPositioning
			true,  // supportsSplashScreen
			false  // needsVulkanLoader
		},
		&getWindowFlags,
		&probeImpl,
		&preInit,
		&createDirect3D8Impl,
		nullptr,
		&canSubmitFrameImpl,
		&getLastErrorImpl
	};
	return kDescriptor;
}

} // namespace OpenGL
} // namespace Graphics
} // namespace GeneralsX
