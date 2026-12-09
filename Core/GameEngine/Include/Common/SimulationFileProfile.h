/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <cstring>

// GeneralsX @feature Captain97r 26/11/2026 Store frame-stamped replays and saves only under their matching simulation rules.
namespace SimulationFileProfile
{
	// GeneralsX @feature Captain97r 05/12/2026 Read both clocks, while preserving the build's recording format.
	// GeneralsX @build Captain97r 08/12/2026 Share the signature arrays and the selected reference across translation units.
	inline constexpr char retailReplay[] = "GENREP";
#if RTS_ZEROHOUR
	inline constexpr char nativeReplay[] = "GX60Z4";
	constexpr unsigned char nativeSaveVersion = 0x62;
#else
	inline constexpr char nativeReplay[] = "GX60G4";
	constexpr unsigned char nativeSaveVersion = 0x63;
#endif
#ifdef RTS_EXPERIMENTAL_60HZ_SIMULATION
	inline constexpr auto &replaySignature = nativeReplay;
	constexpr unsigned char saveVersion = nativeSaveVersion;
#else
	inline constexpr auto &replaySignature = retailReplay;
	constexpr unsigned char saveVersion = 2;
#endif
	constexpr int signatureLength = sizeof(retailReplay) - 1;
	static_assert(sizeof(nativeReplay) == sizeof(retailReplay), "Replay signatures must have equal width");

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

	constexpr bool acceptsSave(unsigned char version)
	{
#ifdef RTS_EXPERIMENTAL_60HZ_SIMULATION
		return version == saveVersion;
#else
		return version <= saveVersion;
#endif
	}
}
