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
//  DeepCRC.h
//  Public entry point for DeepCRC snapshot dumping
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Extract DeepCRC from GameLogic/XferCRC
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"

#if DEEP_CRC_TO_MEMORY
#include <cstddef>
#include <vector>

namespace GeneralsX
{
namespace Diagnostics
{

/**
 * Write the rolling DeepCRC snapshot ring buffer to Debug/deep_crc_<timestamp>_f<frame>.bin.
 * Preserves the exact binary layout expected by scripts/qa/parse_deep_crc.py.
 */
void writeCRCBuffersToDisk(
	UnsignedInt frame,
	const std::vector<UnsignedByte> *buffers,
	size_t bufferCount,
	size_t bufferIndex);

} // namespace Diagnostics
} // namespace GeneralsX
#endif
