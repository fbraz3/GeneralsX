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
//  WebGLGraphicsDriver.cpp
//  Emscripten WebGL2 (OpenGL ES 3.0) graphics driver descriptor
//  GeneralsX @feature Mr. Meeseeks 12/12/2026 WebGL2 browser backend
//
////////////////////////////////////////////////////////////////////////////////

#include "WebGLGraphicsDriver.h"

#include "GraphicsDriver/Common/D3D8Frontend.h"
#include "WebGLBackend.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#include <cstdlib>
#include <memory>
#include <string>

namespace GeneralsX
{
namespace Graphics
{
namespace WebGL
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
	// Browser canvas size is managed by WebGLBackend / W3DDisplay; avoid SDL_WINDOW_OPENGL
	// so SDL does not try to initialize EGL before emscripten_webgl_create_context().
	return static_cast<uint32_t>(SDL_WINDOW_HIDDEN);
#else
	return 0u;
#endif
}

bool probeImpl(char *reasonBuffer, size_t reasonSize)
{
	return probeWebGL2Support(reasonBuffer, reasonSize);
}

bool preInit()
{
	setenv("CNC_GENERALS_ZH_PATH", "/GeneralsZH", 1);
	setenv("CNC_GENERALS_PATH", "/Generals", 1);
	return true;
}

bool canSubmitFrameImpl()
{
	return WebGLBackend::canSubmitFrameActive();
}

::IDirect3D8 *createDirect3D8Impl(uint32_t)
{
	s_lastError.clear();
	auto backend = std::make_unique<WebGLBackend>(&s_lastError);
	::IDirect3D8 *iface = Common::createD3D8Frontend(std::move(backend));
	if (!iface && s_lastError.empty())
	{
		s_lastError = "Failed to initialize WebGL2 (OpenGL ES 3.0) graphics backend";
	}
	return iface;
}

} // namespace

const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::Emscripten;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"WebGLGraphicsDriver is only supported on Emscripten builds");

	static const GraphicsDriverDescriptor kDescriptor = {
		"webgl2",
		"webgl",
		"WebGL2 (Browser)",
		"WebGL2 / OpenGL ES 3.0 (Browser)",
		kSupportedPlatforms,
		60,
		true,
		{
			true,  // supportsNativeMSAA
			false, // preferImmediatePresent
			false, // needsHighPixelDensity
			false, // allowsWindowResize
			false, // supportsWindowPositioning
			false, // supportsSplashScreen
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

} // namespace WebGL
} // namespace Graphics
} // namespace GeneralsX
