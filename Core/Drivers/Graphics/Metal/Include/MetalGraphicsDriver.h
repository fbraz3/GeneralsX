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
//  MetalGraphicsDriver.h
//  Native macOS Metal graphics driver descriptor declaration
//  GeneralsX @feature Mr. Meeseeks 09/12/2026 Phase 3B Metal backend
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "GraphicsDriver/GraphicsDriver.h"

namespace GeneralsX
{
namespace Graphics
{
namespace Metal
{

const GraphicsDriverDescriptor &getDriverDescriptor();

} // namespace Metal
} // namespace Graphics
} // namespace GeneralsX
