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
//  AudioDriverFactory.cpp
//  Central dispatch and lifecycle management for modular audio drivers
//  GeneralsX @refactor Mr. Meeseeks 12/06/2026 Single factory for MiniAudio, OpenAL, Miles, and Null drivers
//
////////////////////////////////////////////////////////////////////////////////

#include "AudioDriver/AudioDriver.h"
#include "Common/GameMemory.h"
#include "Common/GlobalData.h"
#include "Common/OptionPreferences.h"
#include "NullAudioManager.h"

#ifdef SAGE_USE_MINIAUDIO
#include "MiniAudioManager.h"
#endif

#ifdef SAGE_USE_OPENAL
#include "OpenALAudioManager.h"
#endif

#if defined(_WIN32) && !defined(SAGE_USE_MINIAUDIO) && !defined(SAGE_USE_OPENAL)
#include "MilesAudioDevice/MilesAudioManager.h"
#endif

#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace GeneralsX
{
namespace Audio
{
namespace
{

enum class DriverKind
{
	Null,
	Miniaudio,
	OpenAL,
	Miles
};

bool equalsIgnoreCase(const char *a, const char *b)
{
	if (!a || !b) {
		return false;
	}
	while (*a && *b) {
		if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b))) {
			return false;
		}
		++a;
		++b;
	}
	return *a == '\0' && *b == '\0';
}

DriverKind getDefaultCompiledDriver()
{
#ifdef SAGE_USE_MINIAUDIO
	return DriverKind::Miniaudio;
#elif defined(SAGE_USE_OPENAL)
	return DriverKind::OpenAL;
#elif defined(_WIN32)
	return DriverKind::Miles;
#else
	return DriverKind::Null;
#endif
}

bool isDriverCompiled(DriverKind kind)
{
	switch (kind) {
	case DriverKind::Null:
		return true;
	case DriverKind::Miniaudio:
#ifdef SAGE_USE_MINIAUDIO
		return true;
#else
		return false;
#endif
	case DriverKind::OpenAL:
#ifdef SAGE_USE_OPENAL
		return true;
#else
		return false;
#endif
	case DriverKind::Miles:
#if defined(_WIN32) && !defined(SAGE_USE_MINIAUDIO) && !defined(SAGE_USE_OPENAL)
		return true;
#else
		return false;
#endif
	}
	return false;
}

const char *driverKindToName(DriverKind kind)
{
	switch (kind) {
	case DriverKind::Miniaudio: return "miniaudio";
	case DriverKind::OpenAL:    return "openal";
	case DriverKind::Miles:     return "miles";
	case DriverKind::Null:      return "null";
	}
	return "null";
}

DriverKind resolveDriver(const char *preferredDriver, bool allowPreferences)
{
	AsciiString prefDriver;
	const char *requested = preferredDriver;
	if (!requested || requested[0] == '\0') {
		requested = std::getenv("GENERALSX_AUDIO_DRIVER");
	}
	if ((!requested || requested[0] == '\0') && allowPreferences && TheGlobalData != nullptr) {
		OptionPreferences prefs;
		prefDriver = prefs.getAudioDriver();
		requested = prefDriver.str();
	}

	if (requested && requested[0] != '\0' && !equalsIgnoreCase(requested, "auto")) {
		DriverKind candidate = DriverKind::Null;
		bool matched = false;
		if (equalsIgnoreCase(requested, "miniaudio")) {
			candidate = DriverKind::Miniaudio;
			matched = true;
		} else if (equalsIgnoreCase(requested, "openal")) {
			candidate = DriverKind::OpenAL;
			matched = true;
		} else if (equalsIgnoreCase(requested, "miles")) {
			candidate = DriverKind::Miles;
			matched = true;
		} else if (equalsIgnoreCase(requested, "null") || equalsIgnoreCase(requested, "none")) {
			candidate = DriverKind::Null;
			matched = true;
		}

		if (matched && isDriverCompiled(candidate)) {
			return candidate;
		}

		fprintf(stderr, "WARNING: Requested audio driver '%s' is not available in this build; using '%s'\n",
			requested, driverKindToName(getDefaultCompiledDriver()));
	}

	return getDefaultCompiledDriver();
}

DriverKind s_activeDriver = DriverKind::Null;
bool s_activeDriverInitialized = false;

} // namespace

void preInitAudioDriver(const char *preferredDriver)
{
	const DriverKind driver = resolveDriver(preferredDriver, false);
#ifdef SAGE_USE_OPENAL
	if (driver == DriverKind::OpenAL) {
		OpenAL::preInitOpenALDriver();
	}
#else
	(void)driver;
#endif
}

::AudioManager *createAudioManager(Bool dummy, const char *preferredDriver)
{
	const DriverKind driver = resolveDriver(preferredDriver, true);

#if defined(_WIN32) && !defined(SAGE_USE_MINIAUDIO) && !defined(SAGE_USE_OPENAL)
	if (driver == DriverKind::Miles) {
		s_activeDriver = DriverKind::Miles;
		s_activeDriverInitialized = true;
		if (dummy) {
			return NEW MilesAudioManagerDummy;
		}
		return NEW MilesAudioManager;
	}
#endif

	if (dummy || (TheGlobalData && !TheGlobalData->m_audioOn)) {
		s_activeDriver = DriverKind::Null;
		s_activeDriverInitialized = true;
		fprintf(stderr, "INFO: Creating NullAudio audio backend\n");
		return NEW Null::NullAudioManager;
	}

	s_activeDriver = driver;
	s_activeDriverInitialized = true;

	switch (driver) {
#ifdef SAGE_USE_MINIAUDIO
	case DriverKind::Miniaudio:
		fprintf(stderr, "INFO: Creating MiniAudio audio backend\n");
		return NEW Miniaudio::MiniAudioManager;
#endif
#ifdef SAGE_USE_OPENAL
	case DriverKind::OpenAL:
		OpenAL::preInitOpenALDriver();
		fprintf(stderr, "INFO: Creating OpenAL audio backend\n");
		return NEW OpenAL::OpenALAudioManager;
#endif
	case DriverKind::Null:
	default:
		fprintf(stderr, "INFO: Creating NullAudio audio backend\n");
		return NEW Null::NullAudioManager;
	}
}

const char *getActiveAudioDriverName()
{
	if (s_activeDriverInitialized) {
		return driverKindToName(s_activeDriver);
	}
	return driverKindToName(resolveDriver(nullptr, true));
}

std::vector<const char *> getAvailableAudioDrivers()
{
	std::vector<const char *> drivers;
	drivers.push_back("auto");
#ifdef SAGE_USE_MINIAUDIO
	drivers.push_back("miniaudio");
#endif
#ifdef SAGE_USE_OPENAL
	drivers.push_back("openal");
#endif
#if defined(_WIN32) && !defined(SAGE_USE_MINIAUDIO) && !defined(SAGE_USE_OPENAL)
	drivers.push_back("miles");
#endif
	drivers.push_back("null");
	return drivers;
}

const char *getAudioDriverDisplayName(const char *driverId)
{
	if (!driverId || equalsIgnoreCase(driverId, "auto")) {
		return "Auto (Default)";
	}
	if (equalsIgnoreCase(driverId, "miniaudio")) {
		return "MiniAudio";
	}
	if (equalsIgnoreCase(driverId, "openal")) {
		return "OpenAL";
	}
	if (equalsIgnoreCase(driverId, "miles")) {
		return "Miles Sound System";
	}
	if (equalsIgnoreCase(driverId, "null") || equalsIgnoreCase(driverId, "none")) {
		return "Disabled (Null)";
	}
	return driverId;
}

} // namespace Audio
} // namespace GeneralsX
