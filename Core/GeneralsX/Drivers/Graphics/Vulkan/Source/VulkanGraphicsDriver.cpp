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
//  VulkanGraphicsDriver.cpp
//  Native Vulkan 1.1+ graphics driver descriptor
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3C Vulkan backend
//
////////////////////////////////////////////////////////////////////////////////

#include "VulkanGraphicsDriver.h"

#include "GraphicsDriver/Common/D3D8Frontend.h"
#include "VulkanBackend.h"
#include "VulkanFunctions.h"

#ifdef SAGE_USE_SDL3
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#endif

#if defined(__linux__)
#include <glob.h>
#include <cctype>
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

namespace GeneralsX
{
namespace Graphics
{
namespace Vulkan
{
namespace
{

std::string s_lastError;

void filterSoftwareVulkanICDs()
{
#if defined(__linux__)
	if (std::getenv("VK_DRIVER_FILES") || std::getenv("VK_ICD_FILENAMES"))
	{
		return;
	}

	auto icdIsSoftware = [](const char *name) -> bool {
		char low[256] = "";
		for (int i = 0; name[i] && i < 255; ++i)
		{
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
	for (int i = 0; patterns[i]; ++i)
	{
		if (glob(patterns[i], gflags, nullptr, &gl) == 0)
		{
			gflags = GLOB_APPEND;
		}
	}

	bool foundHw = false;
	for (size_t i = 0; i < gl.gl_pathc; ++i)
	{
		const char *path = gl.gl_pathv[i];
		const char *base = std::strrchr(path, '/');
		base = base ? base + 1 : path;
		if (icdIsSoftware(base))
		{
			fprintf(stderr, "INFO: Vulkan ICD filter: skipping software ICD '%s'\n", base);
			continue;
		}
		if (foundHw)
		{
			std::strncat(hwIcds, ":", sizeof(hwIcds) - std::strlen(hwIcds) - 1);
		}
		std::strncat(hwIcds, path, sizeof(hwIcds) - std::strlen(hwIcds) - 1);
		foundHw = true;
	}
	globfree(&gl);

	if (foundHw)
	{
		setenv("VK_DRIVER_FILES", hwIcds, 1);
		fprintf(stderr, "INFO: Vulkan ICD filter: VK_DRIVER_FILES=%s\n", hwIcds);
	}
	else
	{
		fprintf(stderr, "WARNING: Vulkan ICD filter: no hardware ICDs found, LLVMpipe exclusion skipped\n");
	}
#endif
}

const char *getLastErrorImpl()
{
	return s_lastError.c_str();
}

uint32_t getWindowFlags()
{
#ifdef SAGE_USE_SDL3
#if defined(__APPLE__)
	return static_cast<uint32_t>(
		SDL_WINDOW_VULKAN |
		SDL_WINDOW_RESIZABLE |
		SDL_WINDOW_HIDDEN |
		SDL_WINDOW_HIGH_PIXEL_DENSITY);
#else
	return static_cast<uint32_t>(SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN);
#endif
#else
	return 0u;
#endif
}

bool probeImpl(char *reasonBuffer, size_t reasonSize)
{
	filterSoftwareVulkanICDs();
	return probeVulkanSupport(reasonBuffer, reasonSize);
}

bool preInit()
{
	filterSoftwareVulkanICDs();
	return true;
}

void shutdownImpl()
{
#ifdef SAGE_USE_SDL3
	SDL_Vulkan_UnloadLibrary();
#endif
}

bool canSubmitFrameImpl()
{
	return VulkanBackend::canSubmitFrameActive();
}

::IDirect3D8 *createDirect3D8Impl(uint32_t)
{
	s_lastError.clear();
	auto backend = std::make_unique<VulkanBackend>(&s_lastError);
	::IDirect3D8 *iface = Common::createD3D8Frontend(std::move(backend));
	if (!iface && s_lastError.empty())
	{
		s_lastError = "Failed to initialize Vulkan graphics backend";
	}
	return iface;
}

} // namespace

const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::Linux | GraphicsPlatform::MacOS | GraphicsPlatform::Windows;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"VulkanGraphicsDriver is only supported on Linux, macOS, and Windows");

#if defined(__APPLE__)
	constexpr bool kHighPixelDensity = true;
#else
	constexpr bool kHighPixelDensity = false;
#endif

	static const GraphicsDriverDescriptor kDescriptor = {
		"vulkan",
		"vk",
		"Vulkan (Native)",
		"Vulkan 1.1+",
		kSupportedPlatforms,
		100,
		true,
		{
			true,              // supportsNativeMSAA
			false,             // preferImmediatePresent
			kHighPixelDensity, // needsHighPixelDensity
			true,              // allowsWindowResize
			true,              // supportsWindowPositioning
			true,              // supportsSplashScreen
			true               // needsVulkanLoader
		},
		&getWindowFlags,
		&probeImpl,
		&preInit,
		&createDirect3D8Impl,
		&shutdownImpl,
		&canSubmitFrameImpl,
		&getLastErrorImpl
	};
	return kDescriptor;
}

} // namespace Vulkan
} // namespace Graphics
} // namespace GeneralsX
