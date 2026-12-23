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
//  MetalGraphicsDriver.cpp
//  Native macOS Metal graphics driver descriptor
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3B Metal backend
//
////////////////////////////////////////////////////////////////////////////////

#include "MetalGraphicsDriver.h"

#include "GraphicsDriver/Common/D3D8Frontend.h"
#include "MetalBackend.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#include <memory>
#include <string>

namespace GeneralsX
{
namespace Graphics
{
namespace Metal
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
		SDL_WINDOW_METAL |
		SDL_WINDOW_RESIZABLE |
		SDL_WINDOW_HIDDEN |
		SDL_WINDOW_HIGH_PIXEL_DENSITY);
#else
	return 0u;
#endif
}

bool probeImpl(char *reasonBuffer, size_t reasonSize)
{
	return probeMetalDevice(reasonBuffer, reasonSize);
}

bool canSubmitFrameImpl()
{
	return MetalBackend::canSubmitFrameActive();
}

::IDirect3D8 *createDirect3D8Impl(uint32_t)
{
	s_lastError.clear();
	auto backend = std::make_unique<MetalBackend>(&s_lastError);
	::IDirect3D8 *iface = Common::createD3D8Frontend(std::move(backend));
	if (!iface && s_lastError.empty())
	{
		s_lastError = "Failed to initialize Metal graphics backend";
	}
	return iface;
}

} // namespace

const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::MacOS;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"MetalGraphicsDriver is only supported on macOS");

	static const GraphicsDriverDescriptor kDescriptor = {
		"metal",
		"mtl",
		"Metal (Native)",
		"macOS Metal",
		kSupportedPlatforms,
		100,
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
		nullptr,
		&createDirect3D8Impl,
		nullptr,
		&canSubmitFrameImpl,
		&getLastErrorImpl
	};
	return kDescriptor;
}

} // namespace Metal
} // namespace Graphics
} // namespace GeneralsX
