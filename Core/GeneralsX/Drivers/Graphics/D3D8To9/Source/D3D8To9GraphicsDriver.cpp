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
//  D3D8To9GraphicsDriver.cpp
//  Embedded d3d8to9 (Direct3D 8 -> Direct3D 9) backend implementation for Windows x64
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Isolate d3d8to9 under Core/GeneralsX/Drivers/Graphics/
//
////////////////////////////////////////////////////////////////////////////////

#include "D3D8To9GraphicsDriver.h"

#include "DbgHelpGuard.h"
#include "gx_d3d8to9.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#include <cstdio>
#include <string>

namespace GeneralsX
{
namespace Graphics
{
namespace D3D8To9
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

::IDirect3D8 *createDirect3D8Impl(uint32_t sdkVersion)
{
	s_lastError.clear();
	DbgHelpGuard dbgHelpGuard;
	char why[256] = "";
	::IDirect3D8 *const iface = static_cast<::IDirect3D8 *>(
		gx_d3d8to9_Direct3DCreate8(sdkVersion, why, sizeof(why)));
	if (!iface) {
		s_lastError = why[0] != '\0' ? why : "Failed to initialize Direct3D 9";
	}
	fprintf(stderr, "[GXGFX] d3d9=%ls%s%s\n",
		gx_d3d8to9_LoadedD3D9Path(),
		iface != nullptr ? "" : " FAILED: ",
		iface != nullptr ? "" : why);
	fprintf(stderr, "[GXGFX] backend=d3d8to9\n");
	fflush(stderr);
	return iface;
}

} // namespace

const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::Windows;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"D3D8To9GraphicsDriver is only supported on Windows builds");

	static const GraphicsDriverDescriptor kDescriptor = {
		"d3d8to9",
		"d3d9",
		"Direct3D 9 (d3d8to9)",
		"Direct3D 9",
		kSupportedPlatforms,
		80,
		true,
		{
			false, // supportsNativeMSAA (d3d8to9 renders without MSAA)
			false, // preferImmediatePresent
			false, // needsHighPixelDensity
			true,  // allowsWindowResize
			true,  // supportsWindowPositioning
			true,  // supportsSplashScreen
			false  // needsVulkanLoader
		},
		&getWindowFlags,
		nullptr,
		nullptr,
		&createDirect3D8Impl,
		nullptr,
		nullptr,
		&getLastErrorImpl
	};
	return kDescriptor;
}

} // namespace D3D8To9
} // namespace Graphics
} // namespace GeneralsX
