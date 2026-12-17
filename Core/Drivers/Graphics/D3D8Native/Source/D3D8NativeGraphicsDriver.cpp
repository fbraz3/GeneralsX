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
//  D3D8NativeGraphicsDriver.cpp
//  Native Windows Direct3D 8 (D3D8.DLL) backend implementation
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Isolate native D3D8.DLL loading
//
////////////////////////////////////////////////////////////////////////////////

#include "D3D8NativeGraphicsDriver.h"

#include <windows.h>
#include <d3d8.h>
#include "DbgHelpGuard.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#endif

#include <cstdio>
#include <string>

namespace GeneralsX
{
namespace Graphics
{
namespace D3D8Native
{
namespace
{

using Direct3DCreate8Fn = IDirect3D8 *(WINAPI *)(UINT);

HMODULE s_d3d8Lib = nullptr;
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
	if (!s_d3d8Lib) {
		s_d3d8Lib = LoadLibraryA("D3D8.DLL");
		if (!s_d3d8Lib) {
			s_lastError = "Failed to load D3D8.DLL";
			fprintf(stderr, "ERROR: D3D8NativeGraphicsDriver - Failed to load D3D8.DLL\n");
			return nullptr;
		}
	}

	auto createFn = reinterpret_cast<Direct3DCreate8Fn>(GetProcAddress(s_d3d8Lib, "Direct3DCreate8"));
	if (!createFn) {
		s_lastError = "Failed to resolve Direct3DCreate8 in D3D8.DLL";
		fprintf(stderr, "ERROR: D3D8NativeGraphicsDriver - Failed to resolve Direct3DCreate8\n");
		FreeLibrary(s_d3d8Lib);
		s_d3d8Lib = nullptr;
		return nullptr;
	}

	DbgHelpGuard dbgHelpGuard;
	IDirect3D8 *iface = createFn(static_cast<UINT>(sdkVersion));
	if (!iface) {
		s_lastError = "Direct3DCreate8 returned NULL";
		fprintf(stderr, "ERROR: D3D8NativeGraphicsDriver - Direct3DCreate8 returned NULL\n");
		FreeLibrary(s_d3d8Lib);
		s_d3d8Lib = nullptr;
	}
	return iface;
}

void shutdownImpl()
{
	if (s_d3d8Lib) {
		FreeLibrary(s_d3d8Lib);
		s_d3d8Lib = nullptr;
	}
}

} // namespace

const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::Windows;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"D3D8NativeGraphicsDriver is only supported on Windows builds");

	static const GraphicsDriverDescriptor kDescriptor = {
		"d3d8",
		"direct3d8",
		"Direct3D 8 (Native)",
		"Direct3D 8 (D3D8.DLL)",
		kSupportedPlatforms,
		50,
		true,
		{
			true,  // supportsNativeMSAA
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
		&shutdownImpl,
		nullptr,
		&getLastErrorImpl
	};
	return kDescriptor;
}

} // namespace D3D8Native
} // namespace Graphics
} // namespace GeneralsX
