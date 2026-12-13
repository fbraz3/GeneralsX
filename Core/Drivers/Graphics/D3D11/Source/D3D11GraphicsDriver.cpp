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
//  D3D11GraphicsDriver.cpp
//  Native Windows Direct3D 11 graphics driver descriptor
//  GeneralsX @feature Antigravity 10/12/2026 Phase 3D Direct3D 11 backend
//
////////////////////////////////////////////////////////////////////////////////

#include "D3D11GraphicsDriver.h"

#include "D3D11Backend.h"
#include "GraphicsDriver/Common/D3D8Frontend.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#include <memory>
#include <string>

namespace GeneralsX
{
namespace Graphics
{
namespace D3D11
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
	return static_cast<uint32_t>(SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN);
#else
	return 0u;
#endif
}

bool probeImpl(char *reasonBuffer, size_t reasonSize)
{
	return probeD3D11Support(reasonBuffer, reasonSize);
}

bool canSubmitFrameImpl()
{
	return D3D11Backend::canSubmitFrameActive();
}

::IDirect3D8 *createDirect3D8Impl(uint32_t)
{
	s_lastError.clear();
	auto backend = std::make_unique<D3D11Backend>(&s_lastError);
	::IDirect3D8 *iface = Common::createD3D8Frontend(std::move(backend));
	if (!iface && s_lastError.empty())
	{
		s_lastError = "Failed to initialize Direct3D 11 graphics backend";
	}
	return iface;
}

} // namespace

const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::Windows;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"D3D11GraphicsDriver is only supported on Windows builds");

	static const GraphicsDriverDescriptor kDescriptor = {
		"d3d11",
		"dx11",
		"Direct3D 11 (Native)",
		"Direct3D 11 (Windows 7+)",
		kSupportedPlatforms,
		100,
		true,
		{
			true,  // supportsNativeMSAA
			true,  // preferImmediatePresent
			false, // needsHighPixelDensity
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

} // namespace D3D11
} // namespace Graphics
} // namespace GeneralsX
