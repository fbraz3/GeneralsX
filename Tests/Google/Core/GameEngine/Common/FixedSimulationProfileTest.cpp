/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <cstring>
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

TEST(FixedSimulationProfile, SaveAndReplayFormatsIdentifyTheirRates)
{
	using namespace SimulationFileProfile;
	ASSERT_EQ(6, signatureLength);
	// GeneralsX @feature Captain97r 02/01/2027 Each rate retains its original file format.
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
		prepareSimulationRateForGame(60);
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

// GeneralsX @feature Captain97r 12/12/2026 LAN initialization runs while the previous world can still use a different clock.
TEST(FixedSimulationProfile, NetworkTimingFollowsTheRoomBeforeMapLoad)
{
	ASSERT_EQ(nullptr, TheNetwork);
	for (Int rate : {30, 60, 30})
	{
		SCOPED_TRACE(rate);
		const Int shellRate = rate == 30 ? 60 : 30;
		prepareSimulationRateForGame(shellRate);
		TheNetwork = NetworkInterface::createNetwork(rate);
		EXPECT_EQ(shellRate, getSimulationRate());
		EXPECT_EQ(rate, getNetworkSimulationRate());
		EXPECT_EQ(5 * rate / BaseFps, MIN_LOGIC_FRAMES);
		EXPECT_EQ(4 * rate / BaseFps, MIN_RUNAHEAD);
		EXPECT_EQ(128 * rate / BaseFps, MAX_FRAMES_AHEAD);
		EXPECT_EQ((MAX_FRAMES_AHEAD + 1) * 2, FRAME_DATA_LENGTH);
		EXPECT_EQ(MAX_FRAMES_AHEAD / 2 + 1, FRAMES_TO_KEEP);
		EXPECT_EQ(rate, clampNetworkFrameRate(144, 30));
		EXPECT_EQ(rate == 30 ? 20 : 60, clampNetworkFrameRate(144, 20));
		EXPECT_EQ(MIN_LOGIC_FRAMES, clampNetworkFrameRate(1, 120));
#if defined(DEBUG_CRC) && !RETAIL_COMPATIBLE_NETWORKING
		EXPECT_EQ(1, networkCRCIntervalForRate(rate));
#else
		EXPECT_EQ(100 * rate / BaseFps, networkCRCIntervalForRate(rate));
#endif
		delete TheNetwork;
		TheNetwork = nullptr;
		EXPECT_EQ(DefaultSimulationRate, getNetworkSimulationRate());
		EXPECT_EQ(128 * DefaultSimulationRate / BaseFps, MAX_FRAMES_AHEAD);
		EXPECT_EQ(shellRate, getSimulationRate());
	}
	prepareSimulationRateForGame(DefaultSimulationRate);
}

// GeneralsX @feature Captain97r 02/01/2027 The network defaults to 30 Hz even after a 60 Hz game.
TEST(FixedSimulationProfile, NetworkDefaultsToThirtyAfterSixtyHz)
{
	ASSERT_EQ(nullptr, TheNetwork);
	prepareSimulationRateForGame(60);
	TheNetwork = NetworkInterface::createNetwork();
	EXPECT_EQ(30, getNetworkSimulationRate());
	EXPECT_EQ(100, GameInfo::defaultCRCInterval);
	EXPECT_EQ(30, clampNetworkFrameRate(144, 60));
	EXPECT_EQ(128, MAX_FRAMES_AHEAD);
	EXPECT_EQ(60, getSimulationRate());
	delete TheNetwork;
	TheNetwork = nullptr;
	for (Int rate : {0, 45, -1})
	{
		TheNetwork = NetworkInterface::createNetwork(rate);
		EXPECT_EQ(30, TheNetwork->getNativeSimulationRate());
		EXPECT_EQ(128, MAX_FRAMES_AHEAD);
		delete TheNetwork;
		TheNetwork = nullptr;
	}
	prepareSimulationRateForGame(DefaultSimulationRate);
}

TEST(FixedSimulationProfile, NetworkNegotiationRespectsTheEffectiveRenderCap)
{
	for (Int storedCap : {0, 30, 50, 56, 60, 120})
	{
		SCOPED_TRACE(storedCap);
		EXPECT_EQ(LOGICFRAMES_PER_SECOND, clampNetworkFrameRate(144, storedCap));
		EXPECT_EQ(20, clampNetworkFrameRate(20, storedCap));
	}
	EXPECT_EQ(20, clampNetworkFrameRate(144, 20));
}

// GeneralsX @feature Captain97r 12/12/2026 Both LAN wire formats are available regardless of the initial clock.
TEST(FixedSimulationProfile, LANJoinUsesMatchingOpcodeAndPacketLayout)
{
	LANMessage packet{};
	EXPECT_EQ(475u, sizeof(packet));
	EXPECT_EQ(LANMessage::MSG_REQUEST_JOIN, LANMessage::joinRequest(30));
	EXPECT_EQ(LANMessage::MSG_REQUEST_JOIN_60HZ, LANMessage::joinRequest(60));
	for (Int rate : {30, 60, 30})
	{
		packet.setSimulationRate(rate);
		const Int length = packet.wireSize();
		EXPECT_EQ(rate == 30 ? 471 : 475, length);
		EXPECT_EQ(rate, packet.advertisedSimulationRate(length));
		EXPECT_EQ(0, packet.advertisedSimulationRate(length - 1));
		EXPECT_EQ(0, packet.advertisedSimulationRate(length + 1));
	}
	for (uint32_t unsupported : {0u, 0x5A483604u, 0x474E3603u})
	{
		packet.simulationProfile = unsupported;
		EXPECT_EQ(0, packet.advertisedSimulationRate(sizeof(packet)));
		EXPECT_EQ(30, packet.advertisedSimulationRate(LANMessage::legacySize()));
	}
}

// GeneralsX @feature Captain97r 12/12/2026 Fixed clients see the original options and the 30 Hz packet length.
TEST(FixedSimulationProfile, FlexibleRoomAdvertisesWithoutChangingLegacyOptions)
{
	LANMessage packet{};
	packet.messageType = LANMessage::MSG_GAME_ANNOUNCE;
	packet.setSimulationRate(60);
	const char options[] = "M=map;C=200;";
	std::memcpy(packet.GameInfo.options, options, sizeof(options));
	packet.offerFallback();
	EXPECT_EQ(471, packet.wireSize());
	EXPECT_EQ(60, packet.advertisedSimulationRate(packet.wireSize()));
	EXPECT_STREQ(options, packet.GameInfo.options);

	auto &payload = packet.GameInfo.options;
	payload[sizeof(payload) - 1] ^= 1;
	EXPECT_EQ(0, packet.advertisedSimulationRate(packet.wireSize()));

	// Leave no room for the extension. The ordinary full-size 60 Hz announcement must remain valid.
	std::memset(payload, 'A', sizeof(payload) - 1);
	payload[sizeof(payload) - 1] = 0;
	packet.setSimulationRate(60);
	packet.offerFallback();
	EXPECT_EQ(475, packet.wireSize());
	EXPECT_EQ(60, packet.advertisedSimulationRate(packet.wireSize()));
	EXPECT_EQ(sizeof(payload) - 1, std::strlen(payload));
}
