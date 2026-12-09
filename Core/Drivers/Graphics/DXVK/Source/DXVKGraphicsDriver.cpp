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
//  DXVKGraphicsDriver.cpp
//  DXVK (Direct3D 8 -> Vulkan) backend implementation
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Isolate DXVK WSI, ICD filter, and dlopen
//
////////////////////////////////////////////////////////////////////////////////

#include "DXVKGraphicsDriver.h"

#include <d3d8.h>

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#endif

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

#if defined(__linux__)
#include <glob.h>
#endif

namespace GeneralsX
{
namespace Graphics
{
namespace DXVK
{
namespace
{

using Direct3DCreate8Fn = IDirect3D8 *(WINAPI *)(UINT);

void *s_dxvkHandle = nullptr;

/**
 * Exclude software Vulkan ICDs (LLVMpipe/lavapipe) on Linux to prevent static init
 * crashes with LLVM 20.x during vkEnumerateInstanceExtensionProperties().
 * Only applied when VK_DRIVER_FILES and VK_ICD_FILENAMES are unset.
 */
void filterSoftwareVulkanICDs()
{
#if defined(__linux__)
	if (std::getenv("VK_DRIVER_FILES") || std::getenv("VK_ICD_FILENAMES")) {
		return;
	}

	auto icdIsSoftware = [](const char *name) -> bool {
		char low[256] = "";
		for (int i = 0; name[i] && i < 255; ++i) {
			low[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
		}
		return std::strstr(low, "lvp") || std::strstr(low, "lavapipe") ||
		       std::strstr(low, "softpipe") || std::strstr(low, "llvmpipe");
	};

	static char hwIcds[4096] = "";
	hwIcds[0] = '\0';
	const char *patterns[] = {
		"/usr/share/vulkan/icd.d/*.json",
		"/etc/vulkan/icd.d/*.json",
		nullptr
	};

	glob_t gl = {};
	int gflags = 0;
	for (int i = 0; patterns[i]; ++i) {
		if (glob(patterns[i], gflags, nullptr, &gl) == 0) {
			gflags = GLOB_APPEND;
		}
	}

	bool foundHw = false;
	for (size_t i = 0; i < gl.gl_pathc; ++i) {
		const char *path = gl.gl_pathv[i];
		const char *base = std::strrchr(path, '/');
		base = base ? base + 1 : path;
		if (icdIsSoftware(base)) {
			fprintf(stderr, "INFO: Vulkan ICD filter: skipping software ICD '%s'\n", base);
			continue;
		}
		if (foundHw) {
			std::strncat(hwIcds, ":", sizeof(hwIcds) - std::strlen(hwIcds) - 1);
		}
		std::strncat(hwIcds, path, sizeof(hwIcds) - std::strlen(hwIcds) - 1);
		foundHw = true;
	}
	globfree(&gl);

	if (foundHw) {
		setenv("VK_DRIVER_FILES", hwIcds, 1);
		fprintf(stderr, "INFO: Vulkan ICD filter: VK_DRIVER_FILES=%s\n", hwIcds);
	} else {
		fprintf(stderr, "WARNING: Vulkan ICD filter: no hardware ICDs found, LLVMpipe exclusion skipped\n");
		fprintf(stderr, "WARNING: If startup crashes in libvulkan_lvp.so, set VK_DRIVER_FILES manually\n");
	}
#endif
}

uint32_t getWindowFlags()
{
#ifdef SAGE_USE_SDL3
	Uint32 flags = SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN;
#ifdef __APPLE__
	flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
	return static_cast<uint32_t>(flags);
#else
	return 0u;
#endif
}

bool preInit()
{
	setenv("DXVK_WSI_DRIVER", "SDL3", 1);

	// In D3D8, swapchain resets do not require exhaustive destruction of D3DPOOL_DEFAULT subresources.
	if (!std::getenv("DXVK_CONFIG")) {
		setenv("DXVK_CONFIG", "d3d9.countLosableResources = False; d3d9.forceSamplerTypeSpecConstants = False", 0);
	}

	filterSoftwareVulkanICDs();

#ifdef SAGE_USE_SDL3
	fprintf(stderr, "INFO: Loading Vulkan library...\n");
	if (!SDL_Vulkan_LoadLibrary(nullptr)) {
		fprintf(stderr, "WARNING: Failed to load Vulkan: %s\n", SDL_GetError());
		fprintf(stderr, "WARNING: Continuing without Vulkan (may use software rendering)\n");
	}
#endif
	return true;
}

std::string s_lastError;

const char *getLastErrorImpl()
{
	return s_lastError.c_str();
}

::IDirect3D8 *createDirect3D8Impl(uint32_t sdkVersion)
{
	s_lastError.clear();
#if defined(__APPLE__)
	const char *libName = "libdxvk_d3d8.dylib";
#else
	const char *libName = "libdxvk_d3d8.so";
#endif

	if (!s_dxvkHandle) {
		fprintf(stderr, "DEBUG: DXVKGraphicsDriver - Loading %s...\n", libName);
		s_dxvkHandle = dlopen(libName, RTLD_LAZY);
		fprintf(stderr, "DEBUG: DXVKGraphicsDriver - dlopen result: %p\n", s_dxvkHandle);
		if (!s_dxvkHandle) {
			const char *error = dlerror();
			s_lastError = error ? error : "dlopen failed";
			fprintf(stderr, "ERROR: DXVKGraphicsDriver - dlerror(): %s\n", error ? error : "unknown");
			return nullptr;
		}
	}

	auto createFn = reinterpret_cast<Direct3DCreate8Fn>(dlsym(s_dxvkHandle, "Direct3DCreate8"));
	if (!createFn) {
		const char *error = dlerror();
		s_lastError = error ? error : "Failed to resolve Direct3DCreate8";
		fprintf(stderr, "ERROR: DXVKGraphicsDriver - Failed to resolve Direct3DCreate8: %s\n", error ? error : "unknown");
		dlclose(s_dxvkHandle);
		s_dxvkHandle = nullptr;
		return nullptr;
	}

	fprintf(stderr, "DEBUG: DXVKGraphicsDriver - Calling Direct3DCreate8(D3D_SDK_VERSION=%u)\n", sdkVersion);
	IDirect3D8 *iface = createFn(static_cast<UINT>(sdkVersion));
	fprintf(stderr, "DEBUG: DXVKGraphicsDriver - Direct3DCreate8 returned: %p\n", static_cast<void *>(iface));
	if (!iface) {
		s_lastError = "Direct3DCreate8 returned NULL";
		fprintf(stderr, "ERROR: DXVKGraphicsDriver - Direct3DCreate8 returned NULL\n");
		dlclose(s_dxvkHandle);
		s_dxvkHandle = nullptr;
	}
	return iface;
}

void shutdownImpl()
{
	if (s_dxvkHandle) {
		dlclose(s_dxvkHandle);
		s_dxvkHandle = nullptr;
	}
}

} // namespace

const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::Linux | GraphicsPlatform::MacOS;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"DXVKGraphicsDriver is only supported on Linux and macOS builds");

	static const GraphicsDriverDescriptor kDescriptor = {
		"dxvk",
		"vulkan-dxvk",
#if defined(__APPLE__)
		"DXVK (MoltenVK / Metal)",
#else
		"DXVK (Vulkan)",
#endif
		"Vulkan 1.1+ (MoltenVK on macOS)",
		kSupportedPlatforms,
		100,
		true,
		{
			true,  // supportsNativeMSAA
			false, // preferImmediatePresent
#if defined(__APPLE__)
			true,  // needsHighPixelDensity
#else
			false, // needsHighPixelDensity
#endif
			true,  // allowsWindowResize
			true,  // supportsWindowPositioning
			true,  // supportsSplashScreen
			true   // needsVulkanLoader
		},
		&getWindowFlags,
		nullptr, // Do not dlopen/dlclose DXVK during availability probe
		&preInit,
		&createDirect3D8Impl,
		&shutdownImpl,
		nullptr,
		&getLastErrorImpl
	};
	return kDescriptor;
}

} // namespace DXVK
} // namespace Graphics
} // namespace GeneralsX
