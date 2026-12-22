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
//  VideoDriverFactory.cpp
//  Selects the active video player backend (FFmpeg -> Bink Win32 -> Null)
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Modular video driver factory
//
////////////////////////////////////////////////////////////////////////////////

#include "VideoDriver/VideoDriver.h"
#include "Common/GameMemory.h"
#include "GameClient/VideoPlayer.h"

#ifdef RTS_HAS_FFMPEG
#include "FFmpegVideo/FFmpegVideoPlayer.h"
#elif defined(_WIN32)
#include "VideoDevice/Bink/BinkVideoPlayer.h"
#endif

namespace GeneralsX
{
namespace Video
{

VideoPlayerInterface *createVideoPlayer()
{
#ifdef RTS_HAS_FFMPEG
	return NEW FFmpegVideoPlayer;
#elif defined(_WIN32)
	return NEW BinkVideoPlayer;
#else
	return NEW NullVideoPlayer;
#endif
}

} // namespace Video
} // namespace GeneralsX
