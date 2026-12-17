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
//  D3D8Frontend.h
//  Factory creating an IDirect3D8 frontend backed by any IGfxBackend
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Shared Direct3D 8 COM compatibility frontend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/IGfxBackend.h"

#include <memory>

struct IDirect3D8;

namespace GeneralsX
{
namespace Graphics
{
namespace Common
{

/**
 * Initialize `backend` (calls initializeAdapter()) and wrap it in an IDirect3D8 implementation.
 * Returns nullptr and releases `backend` if adapter initialization fails.
 */
::IDirect3D8 *createD3D8Frontend(std::unique_ptr<RHI::IGfxBackend> backend);

} // namespace Common
} // namespace Graphics
} // namespace GeneralsX
