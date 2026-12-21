/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <cstring>

// GeneralsX @feature Captain97r 26/11/2026 Store frame-stamped replays and saves only under their matching simulation rules.
namespace SimulationFileProfile
{
	// GeneralsX @feature Captain97r 05/12/2026 Recognize both simulation clocks.
	// GeneralsX @build Captain97r 08/12/2026 Share the signature arrays across translation units.
	inline constexpr char retailReplay[] = "GENREP";
#if RTS_ZEROHOUR
	inline constexpr char nativeReplay[] = "GX60Z4";
	constexpr unsigned char nativeSaveVersion = 0x62;
#else
	inline constexpr char nativeReplay[] = "GX60G4";
	constexpr unsigned char nativeSaveVersion = 0x63;
#endif
	constexpr unsigned char retailSaveVersion = 2;
	constexpr int signatureLength = sizeof(retailReplay) - 1;
	static_assert(sizeof(nativeReplay) == sizeof(retailReplay), "Replay signatures must have equal width");

	// GeneralsX @feature Captain97r 12/12/2026 Stamp new files with the clock selected for their world.
	constexpr const char *replaySignatureForRate(int rate)
	{
		return rate == 60 ? nativeReplay : retailReplay;
	}

	inline int replayRate(const char *signature, int length)
	{
		if (length != signatureLength)
			return 0;
		if (std::memcmp(signature, retailReplay, signatureLength) == 0)
			return 30;
		if (std::memcmp(signature, nativeReplay, signatureLength) == 0)
			return 60;
		return 0;
	}

	// GeneralsX @feature Captain97r 12/12/2026 Preserve retail saves and accept only this edition's native 60 Hz format.
	constexpr unsigned char saveVersionForRate(int rate)
	{
		return rate == 60 ? nativeSaveVersion : retailSaveVersion;
	}

	constexpr int saveRate(unsigned char version)
	{
		if (version <= retailSaveVersion)
			return 30;
		return version == nativeSaveVersion ? 60 : 0;
	}

	constexpr bool acceptsSave(unsigned char version)
	{
		return saveRate(version) != 0;
	}
}
