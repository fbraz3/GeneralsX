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
//  Descriptor-driven registry and lifecycle dispatch for modular audio drivers
//  GeneralsX @refactor Mr. Meeseeks 12/06/2026 Static AudioDriverDescriptor registry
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

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace GeneralsX
{
namespace Audio
{
namespace
{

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

#if defined(_WIN32) && !defined(SAGE_USE_MINIAUDIO) && !defined(SAGE_USE_OPENAL)
const AudioDriverDescriptor &getMilesDriverDescriptor()
{
	constexpr AudioPlatform kSupportedPlatforms = AudioPlatform::Windows;
	static_assert(hasAudioPlatform(kSupportedPlatforms, getCurrentAudioPlatform()),
		"MilesAudioManager is only supported on Windows builds");

	static const AudioDriverDescriptor kDescriptor = {
		"miles",
		nullptr,
		"Miles Sound System",
		kSupportedPlatforms,
		25,
		true,
		nullptr,
		nullptr,
		[](Bool dummy) -> ::AudioManager * {
			if (dummy) {
				return NEW MilesAudioManagerDummy;
			}
			return NEW MilesAudioManager;
		}
	};
	return kDescriptor;
}
#endif

bool isDescriptorUsable(const AudioDriverDescriptor *desc, bool checkRuntime)
{
	if (!desc || !desc->create) {
		return false;
	}
	if (!hasAudioPlatform(desc->supportedPlatforms, getCurrentAudioPlatform())) {
		return false;
	}
	if (checkRuntime && desc->isAvailableAtRuntime && !desc->isAvailableAtRuntime()) {
		return false;
	}
	return true;
}

const AudioDriverDescriptor *getDefaultDriver(bool checkRuntime)
{
	for (const AudioDriverDescriptor *desc : getRegisteredAudioDrivers()) {
		if (isDescriptorUsable(desc, checkRuntime)) {
			return desc;
		}
	}
	return &Null::getDriverDescriptor();
}

const AudioDriverDescriptor *findDescriptorById(const char *id)
{
	if (!id || id[0] == '\0') {
		return nullptr;
	}
	for (const AudioDriverDescriptor *desc : getRegisteredAudioDrivers()) {
		if (!desc) {
			continue;
		}
		if (equalsIgnoreCase(id, desc->id) || (desc->alias && equalsIgnoreCase(id, desc->alias))) {
			return desc;
		}
	}
	return nullptr;
}

const AudioDriverDescriptor *s_activeDriver = nullptr;
const AudioDriverDescriptor *s_preInitedDriver = nullptr;

void runPreInitOnce(const AudioDriverDescriptor *desc)
{
	if (desc && desc->preInit && s_preInitedDriver != desc) {
		desc->preInit();
		s_preInitedDriver = desc;
	}
}

const AudioDriverDescriptor *resolveDriver(const char *preferredDriver, bool allowPreferences, bool checkRuntime)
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

	const AudioDriverDescriptor *fallback = getDefaultDriver(checkRuntime);
	if (requested && requested[0] != '\0' && !equalsIgnoreCase(requested, "auto")) {
		const AudioDriverDescriptor *candidate = findDescriptorById(requested);
		if (isDescriptorUsable(candidate, checkRuntime)) {
			return candidate;
		}

		fprintf(stderr, "WARNING: Requested audio driver '%s' is not available in this build; using '%s'\n",
			requested, fallback->id);
	}

	return fallback;
}

} // namespace

const std::vector<const AudioDriverDescriptor *> &getRegisteredAudioDrivers()
{
	static const std::vector<const AudioDriverDescriptor *> s_drivers = []() {
		std::vector<const AudioDriverDescriptor *> list;
#ifdef SAGE_USE_MINIAUDIO
		list.push_back(&Miniaudio::getDriverDescriptor());
#endif
#ifdef SAGE_USE_OPENAL
		list.push_back(&OpenAL::getDriverDescriptor());
#endif
#if defined(_WIN32) && !defined(SAGE_USE_MINIAUDIO) && !defined(SAGE_USE_OPENAL)
		list.push_back(&getMilesDriverDescriptor());
#endif
		list.push_back(&Null::getDriverDescriptor());

		std::stable_sort(list.begin(), list.end(), [](const AudioDriverDescriptor *a, const AudioDriverDescriptor *b) {
			return a->defaultPriority > b->defaultPriority;
		});
		return list;
	}();
	return s_drivers;
}

void preInitAudioDriver(const char *preferredDriver)
{
	const AudioDriverDescriptor *driver = resolveDriver(preferredDriver, false, false);
	runPreInitOnce(driver);
}

::AudioManager *createAudioManager(Bool dummy, const char *preferredDriver)
{
	const AudioDriverDescriptor *selected = resolveDriver(preferredDriver, true, true);
	if (!selected->handlesNoAudioInternally && (dummy || (TheGlobalData && !TheGlobalData->m_audioOn))) {
		selected = &Null::getDriverDescriptor();
	}

	s_activeDriver = selected;
	runPreInitOnce(selected);
	fprintf(stderr, "INFO: Creating %s audio backend\n", selected->displayName);
	return selected->create(dummy);
}

const char *getActiveAudioDriverName()
{
	if (s_activeDriver) {
		return s_activeDriver->id;
	}
	return resolveDriver(nullptr, true, true)->id;
}

std::vector<const char *> getAvailableAudioDrivers()
{
	std::vector<const char *> drivers;
	drivers.push_back("auto");
	for (const AudioDriverDescriptor *desc : getRegisteredAudioDrivers()) {
		if (isDescriptorUsable(desc, true)) {
			drivers.push_back(desc->id);
		}
	}
	return drivers;
}

const char *getAudioDriverDisplayName(const char *driverId)
{
	if (!driverId || equalsIgnoreCase(driverId, "auto")) {
		return "Auto (Default)";
	}
	if (const AudioDriverDescriptor *desc = findDescriptorById(driverId)) {
		return desc->displayName;
	}
	return driverId;
}

} // namespace Audio
} // namespace GeneralsX
