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
//  WebGPUD3D8.cpp
//  Thin WebGPU entry point delegating Direct3D 8 compatibility to D3D8Frontend
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Wire WebGPUBackend into shared D3D8Frontend
//
////////////////////////////////////////////////////////////////////////////////

#include "WebGPUDevice/WebGPUD3D8.h"

#include "GraphicsDriver/Common/D3D8Frontend.h"
#include "WebGPUBackend.h"

#include <cstdio>
#include <memory>

IDirect3D8 *CreateWebGPUDirect3D8()
{
	IDirect3D8 *direct3D = GeneralsX::Graphics::Common::createD3D8Frontend(
		std::make_unique<GeneralsX::Graphics::WebGPU::WebGPUBackend>());
	if (direct3D)
	{
		fprintf(stderr, "INFO: Direct3D 8 compatibility initialized with Chrome WebGPU\n");
	}
	return direct3D;
}

bool WebGPUDeviceCanSubmitFrame()
{
	return GeneralsX::Graphics::WebGPU::WebGPUBackend::canActiveDeviceSubmitFrame();
}
