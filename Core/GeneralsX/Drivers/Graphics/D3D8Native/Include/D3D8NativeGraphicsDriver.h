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
//  D3D8NativeGraphicsDriver.h
//  Native Windows Direct3D 8 (D3D8.DLL) graphics driver descriptor
//  GeneralsX @refactor Mr. Meeseeks 08/12/2026 Isolate native D3D8.DLL loading
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/GraphicsDriver.h"

namespace GeneralsX
{
namespace Graphics
{
namespace D3D8Native
{

const GraphicsDriverDescriptor &getDriverDescriptor();

} // namespace D3D8Native
} // namespace Graphics
} // namespace GeneralsX
