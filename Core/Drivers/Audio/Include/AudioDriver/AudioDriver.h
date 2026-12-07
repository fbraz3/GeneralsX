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
//  AudioDriver.h
//  Public factory and lifecycle entry points for modular audio drivers
//  GeneralsX @refactor Mr. Meeseeks 12/06/2026 Decouple game code from concrete audio drivers
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"
#include <vector>

class AudioManager;

namespace GeneralsX
{
namespace Audio
{

/**
 * Perform driver-specific pre-initialization before audio/video subsystems load
 * (for example, environment workarounds required by a backend before library init).
 */
void preInitAudioDriver(const char *preferredDriver = nullptr);

/**
 * Instantiate the active AudioManager driver (or NullAudioManager when dummy/disabled).
 * Selection honors preferredDriver, GENERALSX_AUDIO_DRIVER env var, or compile-time default.
 */
::AudioManager *createAudioManager(Bool dummy, const char *preferredDriver = nullptr);

/**
 * Return the lowercase identifier of the active or default audio driver ("miniaudio", "openal", "miles", "null").
 */
const char *getActiveAudioDriverName();

/**
 * Return the list of driver identifiers selectable in the current build
 * (always starting with "auto" and ending with "null").
 */
std::vector<const char *> getAvailableAudioDrivers();

/**
 * Return a human-readable label for a driver identifier ("auto", "miniaudio", "openal", "miles", "null").
 */
const char *getAudioDriverDisplayName(const char *driverId);

} // namespace Audio
} // namespace GeneralsX
