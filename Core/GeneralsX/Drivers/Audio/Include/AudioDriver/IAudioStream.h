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
//  IAudioStream.h
//  Abstract PCM audio stream interface for modular audio drivers
//  GeneralsX @refactor Mr. Meeseeks 12/06/2026 Introduce backend-agnostic audio stream interface
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <cstdint>

namespace GeneralsX
{
namespace Audio
{

/**
 * Sample format for PCM frames pushed into an IAudioStream.
 */
enum class AudioSampleFormat
{
	Unknown,
	U8,
	S16,
	F32
};

/**
 * Backend-agnostic streaming audio interface (used for video audio playback, etc.).
 * Audio drivers implement this interface without exposing driver-specific headers/types.
 */
class IAudioStream
{
public:
	virtual ~IAudioStream() = default;

	virtual bool bufferData(const uint8_t *data, size_t dataSize, AudioSampleFormat format, int sampleRate, int channels) = 0;
	virtual bool isPlaying() = 0;
	virtual void update() = 0;
	virtual void reset() = 0;

	virtual void play() = 0;
	virtual void pause() = 0;
	virtual void stop() = 0;
	virtual void setVolume(float vol) = 0;
};

} // namespace Audio
} // namespace GeneralsX
