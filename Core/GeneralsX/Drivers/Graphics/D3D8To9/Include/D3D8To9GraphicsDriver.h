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
//  D3D8To9GraphicsDriver.h
//  Embedded d3d8to9 (Direct3D 8 -> Direct3D 9) graphics driver descriptor
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Isolate d3d8to9 backend under Core/GeneralsX/Drivers/Graphics/
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/GraphicsDriver.h"

namespace GeneralsX
{
namespace Graphics
{
namespace D3D8To9
{

const GraphicsDriverDescriptor &getDriverDescriptor();

} // namespace D3D8To9
} // namespace Graphics
} // namespace GeneralsX
