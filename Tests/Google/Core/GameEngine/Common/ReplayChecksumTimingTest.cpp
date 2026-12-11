/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <gtest/gtest.h>

#include "Common/CRCDebug.h"
#include "Common/INI.h"
#include "GameNetwork/GameInfo.h"

TEST(ReplayChecksumTiming, NormalDefaultsHaveTheRetailPeriodInGameTime)
{
	// GeneralsX @feature Captain97r 12/12/2026 Check the replay cadence independently of the network build.
	for (Int rate : {30, 60})
	{
		const Int maximum = GameInfo::crcIntervalForRate(rate);
		EXPECT_EQ(100 * rate, GameInfo::clampCRCInterval(REPLAY_CRC_INTERVAL, maximum) * BaseFps);
		EXPECT_EQ(37, GameInfo::clampCRCInterval(37, maximum));
		EXPECT_EQ(100, GameInfo::clampCRCInterval(100, maximum));
		EXPECT_EQ(maximum, GameInfo::clampCRCInterval(250, maximum));
	}
#if defined(DEBUG_CRC) && !RETAIL_COMPATIBLE_NETWORKING
	EXPECT_EQ(1, NET_CRC_INTERVAL);
#else
	EXPECT_EQ(100 * LOGICFRAMES_PER_SECOND, NET_CRC_INTERVAL * BaseFps);
#endif
}

TEST(ReplayChecksumTiming, ExplicitIntervalsAreInSimulationTicks)
{
	EXPECT_EQ(1, GameInfo::clampCRCInterval(1));
	EXPECT_EQ(37, GameInfo::clampCRCInterval(37));
	EXPECT_EQ(100, GameInfo::clampCRCInterval(100));
	EXPECT_EQ(GameInfo::defaultCRCInterval, GameInfo::clampCRCInterval(GameInfo::defaultCRCInterval + 1));
	EXPECT_EQ(GameInfo::defaultCRCInterval, GameInfo::clampCRCInterval(0));
}
