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
//  VideoDriver.h
//  Public factory entry point for modular video drivers (no FFmpeg/Bink headers)
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolate video driver selection
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

class VideoPlayerInterface;

namespace GeneralsX
{
namespace Video
{

/**
 * Instantiate the active VideoPlayerInterface backend (FFmpeg -> Bink -> Null).
 */
VideoPlayerInterface *createVideoPlayer();

} // namespace Video
} // namespace GeneralsX
