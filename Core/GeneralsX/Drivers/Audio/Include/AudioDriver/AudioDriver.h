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
#include <cstdint>
#include <vector>

class AudioManager;

namespace GeneralsX
{
namespace Audio
{

/**
 * Target operating system bitmask used by drivers to declare supported platforms at compile time.
 */
enum class AudioPlatform : uint32_t
{
	None       = 0u,
	Windows    = 1u << 0,
	Linux      = 1u << 1,
	MacOS      = 1u << 2,
	Emscripten = 1u << 3,
	Other      = 1u << 4,
	All        = Windows | Linux | MacOS | Emscripten | Other
};

constexpr AudioPlatform operator|(AudioPlatform lhs, AudioPlatform rhs)
{
	return static_cast<AudioPlatform>(static_cast<uint32_t>(lhs) | static_cast<uint32_t>(rhs));
}

constexpr AudioPlatform operator&(AudioPlatform lhs, AudioPlatform rhs)
{
	return static_cast<AudioPlatform>(static_cast<uint32_t>(lhs) & static_cast<uint32_t>(rhs));
}

constexpr bool hasAudioPlatform(AudioPlatform mask, AudioPlatform target)
{
	return (static_cast<uint32_t>(mask) & static_cast<uint32_t>(target)) != 0u;
}

constexpr AudioPlatform getCurrentAudioPlatform()
{
#if defined(_WIN32)
	return AudioPlatform::Windows;
#elif defined(__EMSCRIPTEN__)
	return AudioPlatform::Emscripten;
#elif defined(__APPLE__)
	return AudioPlatform::MacOS;
#elif defined(__linux__)
	return AudioPlatform::Linux;
#else
	return AudioPlatform::Other;
#endif
}

/**
 * Static contract describing a compiled audio driver module, its OS compatibility, and lifecycle hooks.
 */
struct AudioDriverDescriptor
{
	const char *id;                       // Canonical lowercase identifier (e.g. "miniaudio", "openal", "miles", "null")
	const char *alias;                    // Optional compatibility alias (e.g. "none" for "null"), or nullptr
	const char *displayName;              // Human-readable UI label
	AudioPlatform supportedPlatforms;     // Target OS compatibility bitmask
	int defaultPriority;                  // Higher wins during "auto" selection (Null = 0)
	bool handlesNoAudioInternally;        // True for legacy Win32 Miles (handled before !m_audioOn check)
	bool (*isAvailableAtRuntime)();       // Optional runtime probe (nullptr = always available)
	void (*preInit)();                    // Optional idempotent pre-init hook (must not read OptionPreferences)
	::AudioManager *(*create)(Bool dummy);// Factory creating the driver's AudioManager
};

/**
 * Return all compiled driver descriptors sorted by defaultPriority descending.
 */
const std::vector<const AudioDriverDescriptor *> &getRegisteredAudioDrivers();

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
