/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <filesystem>
#include <random>
#include <gtest/gtest.h>

#include "FileSystemTestFixture.h"
#include "Common/GameState.h"
#include "Common/ScratchMapFile.h"
#include "Common/SimulationFileProfile.h"
#include "Common/SimulationValue.h"
#include "GameNetwork/LANAPI.h"
#include "GameNetwork/networkutil.h"

TEST(FixedSimulationProfile, StockAndExperimentalFilesUseDifferentClocks)
{
	using namespace SimulationFileProfile;
	ASSERT_EQ(6, signatureLength);
	// GeneralsX @feature Captain97r 12/12/2026 Both builds write the same formats for a given offline rate.
	for (int rate : {30, 60})
	{
		EXPECT_EQ(rate, replayRate(replaySignatureForRate(rate), signatureLength));
		EXPECT_EQ(rate, saveRate(saveVersionForRate(rate)));
		EXPECT_TRUE(acceptsSave(saveVersionForRate(rate)));
	}
	EXPECT_EQ(30, replayRate("GENREP", signatureLength));
	EXPECT_EQ(60, replayRate(nativeReplay, signatureLength));
#if RTS_ZEROHOUR
	EXPECT_EQ(0, replayRate("GX60G4", signatureLength));
#else
	EXPECT_EQ(0, replayRate("GX60Z4", signatureLength));
#endif
	EXPECT_EQ(0, replayRate(retailReplay, signatureLength - 1));
	EXPECT_EQ(0, replayRate("GX60RP", signatureLength));
	EXPECT_EQ(0, replayRate("GX60R2", signatureLength));
	EXPECT_EQ(0, replayRate("GX60Z3", signatureLength));
	EXPECT_EQ(0, replayRate("GX60G3", signatureLength));
	EXPECT_EQ(2, saveVersionForRate(30));
	EXPECT_EQ(30, saveRate(0));
	EXPECT_EQ(30, saveRate(1));
	EXPECT_FALSE(acceptsSave(3));
	EXPECT_FALSE(acceptsSave(0x60));
	EXPECT_FALSE(acceptsSave(0x61));
#if RTS_ZEROHOUR
	EXPECT_EQ(0x62, saveVersionForRate(60));
	EXPECT_FALSE(acceptsSave(0x63));
#else
	EXPECT_EQ(0x63, saveVersionForRate(60));
	EXPECT_FALSE(acceptsSave(0x62));
#endif
}

// GeneralsX @feature Captain97r 05/12/2026 Exercise the map data shared by multiple replay worlds.
TEST(FixedSimulationProfile, ParsedTimingsFollowEachReplayClock)
{
	SimulationFrameValue<UnsignedInt> duration;
	SimulationFrameValue<UnsignedInt> oneTick;
	oneTick.setFixedValue(1);
	SimulationRateValue<Real> speed;
	SimulationAccelerationValue<Real> acceleration;
	duration.setMilliseconds(50.0f);
	speed.setPerSecond(120.0f);
	acceleration.setPerSecond(3600.0f);

	for (Int rate : {30, 60, 30})
	{
		prepareSimulationRateForGame(rate);
		EXPECT_EQ(rate, getSimulationRate());
		EXPECT_EQ(1u, static_cast<UnsignedInt>(oneTick));
		EXPECT_EQ(rate == 30 ? 2u : 3u, static_cast<UnsignedInt>(duration));
		EXPECT_FLOAT_EQ(120.0f / rate, static_cast<Real>(speed));
		EXPECT_FLOAT_EQ(3600.0f / (rate * rate), static_cast<Real>(acceleration));
		EXPECT_FLOAT_EQ(1000.0f / rate, MSEC_PER_LOGICFRAME_REAL);
	}

	prepareSimulationRateForGame(DefaultSimulationRate);
	EXPECT_EQ(DefaultSimulationRate, getSimulationRate());
}

// GeneralsX @bugfix Captain97r 12/12/2026 Reset and shutdown must leave a concurrent session's map intact.
TEST(FixedSimulationProfile, ScratchMapCleanupFollowsTheLoadedFile)
{
	const auto dir = std::filesystem::temp_directory_path() /
		("ScratchMapTest_" + std::to_string(std::random_device()()));
	ASSERT_TRUE(std::filesystem::create_directory(dir));
	const AsciiString directory((dir / "").string().c_str());
	AsciiString first((dir / "same.map").string().c_str());
	AsciiString second = first;
	const char data[] = "map";
	{
		ScratchMapFile a, b;
		ASSERT_TRUE(a.write(first, directory, data, sizeof(data)));
		ASSERT_TRUE(b.write(second, directory, data, sizeof(data)));
		EXPECT_STRNE(first.str(), second.str());
		EXPECT_EQ(std::filesystem::path(first.str()).filename(), "same.map");
		EXPECT_EQ(std::filesystem::path(second.str()).filename(), "same.map");
		prepareSimulationRateForGame(DefaultSimulationRate == 30 ? 60 : 30);
		a.clear();
		prepareSimulationRateForGame(DefaultSimulationRate);
		EXPECT_FALSE(std::filesystem::exists(first.str()));
		EXPECT_TRUE(std::filesystem::exists(second.str()));
	}
	EXPECT_FALSE(std::filesystem::exists(second.str()));
	EXPECT_TRUE(std::filesystem::remove(dir));
}

// GeneralsX @bugfix Captain97r 20/12/2026 A missing owner marker can mean another session already reused the slot.
TEST_F(FileSystemTestFixture, PreserveReallocatedScratchDirectory)
{
	namespace fs = std::filesystem;
	ScratchMapFile scratch;
	AsciiString map("mission.map");
	ASSERT_TRUE(scratch.write(map, AsciiString("."), "map", 3));

	// Redirect the relative path to an empty replacement without racing a second process.
	const auto slot = fs::path(map.str()).parent_path();
	ASSERT_TRUE(slot.is_relative());
	const auto other = m_directory / "other";
	const auto replacement = other / slot;
	ASSERT_TRUE(fs::create_directories(replacement));
	fs::current_path(other);
	scratch.clear();
	fs::current_path(m_directory);
	EXPECT_TRUE(fs::is_directory(replacement));
}

// GeneralsX @bugfix Captain97r 20/12/2026 Recover an interrupted extraction without deleting unowned or in-use maps.
TEST_F(FileSystemTestFixture, RecoverAbandonedMapSlot)
{
	namespace fs = std::filesystem;
	writeLooseFile("CHI01.map", "unrelated");
	writeLooseFile(".gx-map-1/.gx-owner", "../CHI01.map");
	writeLooseFile(".gx-map-2/.gx-owner", "old.map");
	writeLooseFile(".gx-map-2/old.map", "partially extracted");

	const AsciiString directory(m_directory.string().c_str());
	AsciiString map((m_directory / "CHI01.map").string().c_str());
	ScratchMapFile scratch;
	ASSERT_TRUE(scratch.write(map, directory, "new", 3));
	EXPECT_EQ(fs::path(map.str()).filename(), "CHI01.map");
	EXPECT_EQ(fs::file_size(map.str()), 3u);
	EXPECT_EQ(fs::file_size("CHI01.map"), 9u);
	EXPECT_TRUE(fs::exists(".gx-map-1/.gx-owner"));
#ifndef __EMSCRIPTEN__
	EXPECT_EQ(fs::path(map.str()).parent_path(), m_directory / ".gx-map-2");
	EXPECT_FALSE(fs::exists(".gx-map-2/old.map"));
#endif
	scratch.clear();
	EXPECT_FALSE(fs::exists(map.str()));
	EXPECT_FALSE(fs::exists(fs::path(map.str()).parent_path()));
}

// GeneralsX @bugfix Captain97r 20/12/2026 A save with no game state cannot supply a valid clock for loading.
TEST_F(FileSystemTestFixture, RejectSaveWithoutGameState)
{
	writeLooseFile("missing-state.sav", "\x06SG_EOF");
	const AsciiString path(std::filesystem::absolute("missing-state.sav").string().c_str());
	GameState state;
	SaveGameInfo info;
	try
	{
		state.getSaveGameInfoFromFile(path, &info);
		FAIL() << "Missing game state was accepted";
	}
	catch (SaveCode error)
	{
		EXPECT_EQ(SC_INVALID_DATA, error);
	}
}

TEST(FixedSimulationProfile, NetworkNegotiationRespectsTheEffectiveRenderCap)
{
	for (Int storedCap : {0, 30, 50, 56, 60, 120})
	{
		SCOPED_TRACE(storedCap);
		EXPECT_EQ(LOGICFRAMES_PER_SECOND, clampNetworkFrameRate(144, storedCap));
		EXPECT_EQ(20, clampNetworkFrameRate(20, storedCap));
	}
	EXPECT_EQ(LOGICFRAMES_PER_SECOND == BaseFps ? 20 : 60, clampNetworkFrameRate(144, 20));
}

TEST(FixedSimulationProfile, LANJoinUsesMatchingOpcodeAndPacketLayout)
{
	LANMessage packet{};
#ifdef RTS_EXPERIMENTAL_60HZ_SIMULATION
	EXPECT_EQ(475u, sizeof(packet));
	EXPECT_EQ(LANMessage::MSG_REQUEST_JOIN_60HZ, LANMessage::localJoinRequest);
	EXPECT_FALSE(packet.matchesSimulationProfile(sizeof(packet)));
	for (uint32_t olderProfile : {0x5A483604u, 0x474E3603u})
	{
		packet.simulationProfile = olderProfile;
		EXPECT_FALSE(packet.matchesSimulationProfile(sizeof(packet)));
	}
	packet.simulationProfile = LANMessage::native60Profile;
#else
	EXPECT_EQ(471u, sizeof(packet));
	EXPECT_EQ(LANMessage::MSG_REQUEST_JOIN, LANMessage::localJoinRequest);
#endif
	EXPECT_TRUE(packet.matchesSimulationProfile(sizeof(packet)));
	EXPECT_FALSE(packet.matchesSimulationProfile(sizeof(packet) - 1));
	EXPECT_FALSE(packet.matchesSimulationProfile(sizeof(packet) + 1));
}
