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
//  WebGLGraphicsDriver.h
//  Emscripten WebGL2 (OpenGL ES 3.0) graphics driver descriptor
//  GeneralsX @feature Mr. Meeseeks 12/12/2026 WebGL2 browser backend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/GraphicsDriver.h"

namespace GeneralsX
{
namespace Graphics
{
namespace WebGL
{

const GraphicsDriverDescriptor &getDriverDescriptor();

} // namespace WebGL
} // namespace Graphics
} // namespace GeneralsX
