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
//  WebGPUGraphicsDriver.cpp
//  Emscripten WebGPU graphics backend adapter
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Isolate WebGPU backend under Core/GeneralsX/Drivers/Graphics/
//
////////////////////////////////////////////////////////////////////////////////

#include "WebGPUGraphicsDriver.h"

#include "WebGPUDevice/WebGPUD3D8.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <cstdio>
#include <cstdlib>

namespace GeneralsX
{
namespace Graphics
{
namespace WebGPU
{
namespace
{

uint32_t getWindowFlags()
{
#ifdef SAGE_USE_SDL3
	// Browser canvas size is synced by WebGPUContext/W3DDisplay; avoid SDL_WINDOW_RESIZABLE so CSS letterboxing does not skew mouse scaling.
	return static_cast<uint32_t>(SDL_WINDOW_HIDDEN);
#else
	return 0u;
#endif
}

bool probeImpl(char *reasonBuffer, size_t reasonSize)
{
#ifdef __EMSCRIPTEN__
	const int hasGpu = EM_ASM_INT({
		return (typeof navigator !== "undefined" && "gpu" in navigator && !!navigator.gpu) ? 1 : 0;
	});
	if (!hasGpu)
	{
		if (reasonBuffer && reasonSize > 0u)
		{
			std::snprintf(reasonBuffer, reasonSize, "navigator.gpu is not available in this browser");
		}
		return false;
	}
#endif
	if (reasonBuffer && reasonSize > 0u)
	{
		reasonBuffer[0] = '\0';
	}
	return true;
}

bool preInit()
{
	setenv("CNC_GENERALS_ZH_PATH", "/GeneralsZH", 1);
	setenv("CNC_GENERALS_PATH", "/Generals", 1);
	return true;
}

::IDirect3D8 *createDirect3D8Impl(uint32_t)
{
	return CreateWebGPUDirect3D8();
}

bool canSubmitFrameImpl()
{
	return WebGPUDeviceCanSubmitFrame();
}

} // namespace

const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::Emscripten;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"WebGPUGraphicsDriver is only supported on Emscripten builds");

	static const GraphicsDriverDescriptor kDescriptor = {
		"webgpu",
		nullptr,
		"WebGPU (Browser)",
		"WebGPU (Browser)",
		kSupportedPlatforms,
		100,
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
		nullptr
	};
	return kDescriptor;
}

} // namespace WebGPU
} // namespace Graphics
} // namespace GeneralsX
