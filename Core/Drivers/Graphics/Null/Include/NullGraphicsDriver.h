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
//  NullGraphicsDriver.h
//  Headless / no-graphics fallback descriptor
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Modular graphics driver registry
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/GraphicsDriver.h"

namespace GeneralsX
{
namespace Graphics
{
namespace Null
{

inline uint32_t getNullWindowFlags()
{
	return 0u;
}

inline ::IDirect3D8 *createNullDirect3D8(uint32_t)
{
	return nullptr;
}

inline const GraphicsDriverDescriptor &getDriverDescriptor()
{
	constexpr GraphicsPlatform kSupportedPlatforms = GraphicsPlatform::All;
	static_assert(hasGraphicsPlatform(kSupportedPlatforms, getCurrentGraphicsPlatform()),
		"NullGraphicsDriver must support all platforms");

	static const GraphicsDriverDescriptor kDescriptor = {
		"null",
		"none",
		"Null (Headless)",
		"None",
		kSupportedPlatforms,
		0,
		false,
		{
			false, // supportsNativeMSAA
			false, // preferImmediatePresent
			false, // needsHighPixelDensity
			true,  // allowsWindowResize
			true,  // supportsWindowPositioning
			false, // supportsSplashScreen
			false  // needsVulkanLoader
		},
		&getNullWindowFlags,
		nullptr,
		nullptr,
		&createNullDirect3D8,
		nullptr,
		nullptr,
		nullptr
	};
	return kDescriptor;
}

} // namespace Null
} // namespace Graphics
} // namespace GeneralsX
