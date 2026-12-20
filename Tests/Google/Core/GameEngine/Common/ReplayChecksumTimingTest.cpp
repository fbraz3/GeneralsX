/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <gtest/gtest.h>

#include "Common/CRCDebug.h"
#include "Common/GameState.h"
#include "Common/INI.h"
#include "Common/SimulationFileProfile.h"
#include "GameLogic/GameMode.h"
#include "GameNetwork/GameInfo.h"

// GeneralsX @bugfix Captain97r 20/12/2026 An inherited mission rate must reach the replay header and checksum interval.
TEST(ReplayChecksumTiming, CampaignAndSkirmishShareTheSelectedRate)
{
	GameState state;
	for (GameMode mode : {GAME_SINGLE_PLAYER, GAME_SKIRMISH})
	{
		for (Int rate : {30, 60})
		{
			state.queueOfflineSimulationRate(rate);
			EXPECT_EQ(DefaultSimulationRate, state.takeNewGameSimulationRate(GAME_LAN));
			EXPECT_EQ(DefaultSimulationRate, state.takeNewGameSimulationRate(GAME_INTERNET));
			const Int selected = state.takeNewGameSimulationRate(mode);
			EXPECT_EQ(rate, selected);
			EXPECT_EQ(rate == 30 ? 100 : 200, GameInfo::crcIntervalForRate(selected));
			EXPECT_STREQ(rate == 30 ? SimulationFileProfile::retailReplay : SimulationFileProfile::nativeReplay,
				SimulationFileProfile::replaySignatureForRate(selected));
		}
	}
}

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
