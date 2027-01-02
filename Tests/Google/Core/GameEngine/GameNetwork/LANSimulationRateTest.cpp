/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "Precompiled/PreRTS.h"
#include <gtest/gtest.h>
#include <cstring>
#include <memory>

#include "../Common/FileSystemTestFixture.h"
#include "Common/GameState.h"
#include "Common/GlobalData.h"
#include "Common/MultiplayerSettings.h"
#include "Common/PlayerTemplate.h"
#include "Common/Recorder.h"
#include "GameClient/MapUtil.h"
#include "GameNetwork/LANAPI.h"
#include "GameNetwork/LANAPICallbacks.h"

namespace {
// GeneralsX @feature Captain97r 12/12/2026 Exercise the LAN lobby without a socket or a running game.
class LANSimulationRate : public FileSystemTestFixture
{
	GlobalData *previousData = TheWritableGlobalData;
	GameState *previousState = TheGameState;
	MapCache *previousMaps = TheMapCache;
	MultiplayerSettings *previousSettings = TheMultiplayerSettings;
	PlayerTemplateStore *previousTemplates = ThePlayerTemplateStore;
	LANAPI *previousLAN = TheLAN;
	std::unique_ptr<GlobalData> data;
	GameState gameState;
	MapCache maps;
	MultiplayerSettings settings;
	PlayerTemplateStore templates;
	void SetUp() override
	{
		// The options parser validates the host's map path using the platform file system.
		FileSystemTestFixture::SetUp();
		data = std::make_unique<GlobalData>();
		TheWritableGlobalData = data.get();
		TheGameState = &gameState;
		TheMapCache = &maps;
		TheMultiplayerSettings = &settings;
		ThePlayerTemplateStore = &templates;
	}
	void TearDown() override
	{
		// GeneralsX @fix Captain97r 28/12/2026 GlobalData's destructor checks the installed instance in debug builds.
		data.reset();
		TheWritableGlobalData = previousData;
		TheGameState = previousState;
		TheMapCache = previousMaps;
		TheMultiplayerSettings = previousSettings;
		ThePlayerTemplateStore = previousTemplates;
		TheLAN = previousLAN;
		FileSystemTestFixture::TearDown();
	}
};

class LobbyTransport : public Transport
{
public:
	LANMessage packets[LANMessage::MSG_REQUEST_JOIN_60HZ + 1]{};
	// GeneralsX @bugfix Captain97r 27/12/2026 Check outgoing room identities independently of the test host's routes.
	UnsignedInt sources[LANMessage::MSG_REQUEST_JOIN_60HZ + 1]{};
	UnsignedInt announcementTarget = 0;
	Bool update() override { return true; }
	Bool queueSendFrom(UnsignedInt sourceIP, UnsignedInt targetIP, UnsignedShort, const UnsignedByte *data, Int length) override
	{
		if (length != LANMessage::legacySize() && length != sizeof(LANMessage))
			return false;
		LANMessage message{};
		std::memcpy(&message, data, length);
		EXPECT_EQ(length, message.wireSize());
		packets[message.messageType] = message;
		sources[message.messageType] = sourceIP;
		if (message.messageType == LANMessage::MSG_GAME_ANNOUNCE)
			announcementTarget = targetIP;
		return true;
	}
};

constexpr UnsignedInt hostIP = 0xc0000201, guestIP = 0xc0000202, legacyIP = 0xc0000203;

// GeneralsX @bugfix Captain97r 02/01/2027 Replay and lobby options share the same player list format.
TEST_F(LANSimulationRate, PlayerNameDelimitersOnlyChangeInSerializedOptions)
{
	ReplayGameInfo room, parsed;
	room.setMap("Maps\\Test\\Test.map");
	room.getSlot(0)->setState(SLOT_PLAYER, L"A,B", hostIP);
	room.getSlot(1)->setState(SLOT_PLAYER, L"\u03a9:1;2", guestIP);
	for (Int i = 2; i < MAX_SLOTS; ++i)
		room.getSlot(i)->setState(SLOT_MAVERICK_AI);

	const AsciiString options = GameInfoToAsciiString(&room);
	EXPECT_STREQ(L"A,B", room.getSlot(0)->getName().str());
	EXPECT_STREQ(L"\u03a9:1;2", room.getSlot(1)->getName().str());
	ASSERT_TRUE(ParseAsciiStringToGameInfo(&parsed, options));
	EXPECT_STREQ(L"A_B", parsed.getSlot(0)->getName().str());
	EXPECT_STREQ(L"\u03a9_1_2", parsed.getSlot(1)->getName().str());
	EXPECT_EQ(guestIP, parsed.getSlot(1)->getIP());
}

// An open slot normally fetches its label from the running game's localization service.
struct OpenTestSlot : LANGameSlot
{
	OpenTestSlot() { m_state = SLOT_OPEN; setAccept(); }
};

class LobbyPeer : public LANAPI
{
public:
	Int starts = 0;
	Int optionUpdates = 0;
	Bool ready = false;
	ReturnType result = RET_UNKNOWN;
	// GeneralsX @bugfix Captain97r 02/01/2027 Also allow tests to create a room through the host API.
	explicit LobbyPeer(UnsignedInt ip)
	{
		TheLAN = this;
		delete m_transport;
		m_transport = new LobbyTransport;
		m_transport->m_inBuffer[0].length = 0;
		m_localIP = ip;
		m_name = ip == hostIP ? L"HostPlayer01" : L"GuestPlayer1";
		ResetGameStartTimer();
	}
	LobbyPeer(UnsignedInt ip, Int rate) : LobbyPeer(ip)
	{
		addGame(new LANGameInfo);
		m_games->enterGame();
		m_games->setLastHeard(timeGetTime());
		m_games->setSeed(1);
		m_games->setName(L"C000020100000001");
		m_games->setMap("Maps\\Test\\Test.map");
		m_games->getLANSlot(0)->setState(SLOT_PLAYER, L"HostPlayer01", hostIP);
		m_games->setSlot(1, OpenTestSlot());
		m_games->setSimulationRate(rate);
		m_games->setCRCInterval(networkCRCIntervalForRate(rate), GameInfo::crcIntervalForRate(rate));
		if (ip == hostIP)
			enterRoom();
	}
	void enterRoom()
	{
		m_currentGame = m_games;
		m_pendingAction = ACT_NONE;
		m_inLobby = false;
		if (m_localIP == guestIP)
			m_currentGame->getLANSlot(1)->setState(SLOT_PLAYER, m_name, guestIP);
	}
	void requestJoin() { RequestGameJoin(m_games, hostIP); }
	// GeneralsX @bugfix Captain97r 27/12/2026 Test the real approval check without writing the user's LAN preferences.
	Bool acceptRate(const LANMessage &reply)
	{
		return acceptJoinRate(reply, *m_games, reply.advertisedSimulationRate(reply.wireSize()));
	}
	UnsignedInt announcementTarget() const { return static_cast<LobbyTransport *>(m_transport)->announcementTarget; }
	UnsignedInt source(LANMessage::Type type) const { return static_cast<LobbyTransport *>(m_transport)->sources[type]; }
	LANMessage sent(LANMessage::Type type) const { return static_cast<LobbyTransport *>(m_transport)->packets[type]; }
	void OnNameChange(UnsignedInt, UnicodeString) override {}
	void OnGameCreate(ReturnType ret) override { result = ret; }
	void OnGameJoin(ReturnType ret, LANGameInfo *) override { result = ret; }
	void OnPlayerJoin(Int, UnicodeString) override {}
	void OnGameList(LANGameInfo *) override {}
	void OnGameOptions(UnsignedInt, Int, AsciiString) override { ++optionUpdates; }
	void OnAccept(UnsignedInt, Bool status) override { ready = status; }
	void OnGameStartTimer(Int) override {} // The real callback needs the localization service.
	void OnGameStart() override { ++starts; }
	void checkMOTD() override {}
	void expireJoin() { m_expiration = timeGetTime() - 1; }
	void pollLobby()
	{
		TheLAN = this;
		// Run an update immediately without refreshing the room or sending periodic announcements.
		m_lastResendTime = timeGetTime();
		m_lastUpdate = m_lastResendTime - 201;
		update();
	}
	void receive(const LANMessage &message, UnsignedInt from)
	{
		// GeneralsX @bugfix Captain97r 27/12/2026 Check the response to this packet, never a previous join.
		auto &packets = static_cast<LobbyTransport *>(m_transport)->packets;
		packets[LANMessage::MSG_JOIN_ACCEPT] = {};
		packets[LANMessage::MSG_JOIN_DENY] = {};
		m_games->setPlayerLastHeard(1, timeGetTime());
		auto &incoming = m_transport->m_inBuffer[0];
		incoming.addr = from;
		incoming.length = message.wireSize();
		std::memcpy(incoming.data, &message, incoming.length);
		m_transport->m_inBuffer[1].length = 0;
		pollLobby();
		// GeneralsX @fix Captain97r 28/12/2026 GoogleTest takes references, so copy the packed length first.
		const Int remaining = incoming.length;
		EXPECT_EQ(0, remaining);
	}
};

// GeneralsX @bugfix Captain97r 28/12/2026 Discovery must not reset or prune a room while its approval is pending.
TEST_F(LANSimulationRate, PendingJoinKeepsItsRoomUntilTimeout)
{
	LobbyPeer host(hostIP, 30), guest(guestIP, 60);
	host.RequestGameAnnounce();
	const LANMessage offer = host.sent(LANMessage::MSG_GAME_ANNOUNCE);
	ASSERT_EQ(LANMessage::MSG_GAME_ANNOUNCE, offer.messageType);

	guest.requestJoin();
	LANGameInfo *room = guest.LookupGameByHost(hostIP);
	ASSERT_NE(nullptr, room);
	const UnsignedInt stale = timeGetTime() - 21000;
	room->setLastHeard(stale);
	guest.receive(offer, legacyIP);
	ASSERT_EQ(room, guest.LookupGameByHost(hostIP));
	EXPECT_EQ(stale, room->getLastHeard());

	guest.receive(offer, hostIP);
	ASSERT_EQ(room, guest.LookupGameByHost(hostIP));
	EXPECT_NE(stale, room->getLastHeard());
	EXPECT_EQ(60, room->getSimulationRate());

	// The next announcement might never arrive. Release the stale room only after the join times out.
	room->setLastHeard(stale);
	guest.pollLobby();
	ASSERT_EQ(room, guest.LookupGameByHost(hostIP));
	guest.expireJoin();
	guest.pollLobby();
	EXPECT_EQ(LANAPI::RET_TIMEOUT, guest.result);
	guest.pollLobby();
	EXPECT_EQ(nullptr, guest.LookupGameByHost(hostIP));
}

// GeneralsX @bugfix Captain97r 27/12/2026 A Direct Connect reply is specific to the requesting client.
TEST_F(LANSimulationRate, DirectConnectRepliesOnlyToTheRequestingGuest)
{
	LobbyPeer host(hostIP, 60), guest(guestIP, 60);
	host.GetMyGame()->allowFallback(true);
	host.GetMyGame()->setIsDirectConnect(true);
	guest.RequestGameJoinDirectConnect(hostIP);
	const LANMessage request = guest.sent(LANMessage::MSG_REQUEST_GAME_INFO);
	ASSERT_EQ(LANMessage::MSG_REQUEST_GAME_INFO, request.messageType);
	host.receive(request, guestIP);
	EXPECT_EQ(guestIP, host.announcementTarget());
	const LANMessage reply = host.sent(LANMessage::MSG_GAME_ANNOUNCE);
	EXPECT_EQ(60, reply.advertisedSimulationRate(reply.wireSize()));
}

TEST_F(LANSimulationRate, RoomControlsUseSlotAddressesWhileDiscoveryAndJoinFollowTheRoute)
{
	LobbyPeer host(hostIP, 60), guest(guestIP, 60);
	guest.RequestLocations();
	ASSERT_EQ(LANMessage::MSG_REQUEST_LOCATIONS, guest.sent(LANMessage::MSG_REQUEST_LOCATIONS).messageType);
	EXPECT_EQ(0u, guest.source(LANMessage::MSG_REQUEST_LOCATIONS));
	guest.requestJoin();
	host.receive(guest.sent(LANMessage::MSG_REQUEST_JOIN_60HZ), guestIP);
	ASSERT_EQ(guestIP, host.GetMyGame()->getIP(1));
	EXPECT_EQ(0u, guest.source(LANMessage::MSG_REQUEST_JOIN_60HZ));

	TheLAN = &guest;
	guest.enterRoom();
	guest.RequestAccept();
	EXPECT_EQ(guestIP, guest.source(LANMessage::MSG_SET_ACCEPT));
	TheLAN = &host;
	host.RequestGameStartTimer(3);
	EXPECT_EQ(hostIP, host.source(LANMessage::MSG_GAME_START_TIMER));
	host.RequestGameStart();
	EXPECT_EQ(hostIP, host.source(LANMessage::MSG_GAME_START));
}

TEST_F(LANSimulationRate, JoinReadyAndStartUseTheRoomRate)
{
	for (const Int rate : {30, 60})
	{
		SCOPED_TRACE(rate);
		const Int other = rate == 30 ? 60 : 30;
		LobbyPeer host(hostIP, rate), guest(guestIP, rate);
		guest.requestJoin();
		const LANMessage join = guest.sent(LANMessage::joinRequest(rate));
		ASSERT_EQ(LANMessage::joinRequest(rate), join.messageType);
		EXPECT_EQ(rate, join.advertisedSimulationRate(join.wireSize()));

		LANMessage wrong = join;
		wrong.messageType = LANMessage::joinRequest(other);
		host.receive(wrong, guestIP);
		EXPECT_TRUE(host.GetMyGame()->getLANSlot(1)->isOpen());
		EXPECT_EQ(LANMessage::MSG_JOIN_DENY, host.sent(LANMessage::MSG_JOIN_DENY).messageType);
		wrong.setSimulationRate(other);
		host.receive(wrong, guestIP);
		EXPECT_TRUE(host.GetMyGame()->getLANSlot(1)->isOpen());

		host.receive(join, guestIP);
		ASSERT_EQ(guestIP, host.GetMyGame()->getIP(1));
		LANMessage reply = host.sent(LANMessage::MSG_JOIN_ACCEPT);
		ASSERT_EQ(LANMessage::MSG_JOIN_ACCEPT, reply.messageType);
		EXPECT_EQ(rate, reply.advertisedSimulationRate(reply.wireSize()));
		reply.setSimulationRate(other);
		guest.receive(reply, hostIP);
		EXPECT_EQ(LANAPI::RET_SIMULATION_MISMATCH, guest.result);
		ASSERT_EQ(nullptr, guest.GetMyGame());

		// A successful client join writes LAN preferences. Enter the test room directly instead.
		guest.enterRoom();
		guest.RequestAccept();
		const LANMessage ready = guest.sent(LANMessage::MSG_SET_ACCEPT);
		wrong = ready;
		wrong.setSimulationRate(other);
		host.receive(wrong, guestIP);
		EXPECT_FALSE(host.ready);
		host.receive(ready, guestIP);
		EXPECT_TRUE(host.ready);
		host.RequestGameStart();
		const LANMessage start = host.sent(LANMessage::MSG_GAME_START);
		wrong = start;
		wrong.setSimulationRate(other);
		guest.receive(wrong, hostIP);
		EXPECT_EQ(0, guest.starts);
		guest.receive(start, hostIP);
		EXPECT_EQ(1, guest.starts);
	}
}

// GeneralsX @feature Captain97r 12/12/2026 A legacy join has no fallback capability stamp.
LANMessage legacyJoin()
{
	LANMessage join{};
	join.messageType = LANMessage::MSG_REQUEST_JOIN;
	CopyWcharToWindowsWideChar(join.name, L"GuestPlayer2", g_lanPlayerNameLength);
	join.GameToJoin.gameIP = hostIP;
	join.GameToJoin.exeCRC = TheGlobalData->m_exeCRC;
	join.GameToJoin.iniCRC = TheGlobalData->m_iniCRC;
	return join;
}

// GeneralsX @bugfix Captain97r 02/01/2027 A host name from preferences must not alias a guest in the advertised roster.
TEST_F(LANSimulationRate, HostUsesTheAdvertisedNameForChatAndJoinChecks)
{
	LobbyPeer host(hostIP);
	host.RequestSetName(L"A,B");
	host.RequestGameCreate(L"", false);
	ASSERT_EQ(LANAPI::RET_OK, host.result);
	LANGameInfo *room = host.GetMyGame();
	ASSERT_NE(nullptr, room);
	room->setSimulationRate(30);
	room->setSlot(1, OpenTestSlot());
	EXPECT_STREQ(L"A_B", host.GetMyName().str());
	EXPECT_EQ(0, room->getSlotNum(host.GetMyName()));

	for (const WideChar *name : {L"A_B", L"a_b", L"C,D"})
	{
		LANMessage join = legacyJoin();
		CopyWcharToWindowsWideChar(join.name, name, g_lanPlayerNameLength);
		host.receive(join, guestIP);
		const LANMessage reply = host.sent(LANMessage::MSG_JOIN_DENY);
		ASSERT_EQ(LANMessage::MSG_JOIN_DENY, reply.messageType);
		const LANAPI::ReturnType reason = reply.GameNotJoined.reason;
		EXPECT_EQ(LANAPI::RET_DUPLICATE_NAME, reason);
	}
	host.receive(legacyJoin(), guestIP);
	EXPECT_EQ(1, room->getSlotNum(L"GuestPlayer2"));
}

// GeneralsX @bugfix Captain97r 27/12/2026 Recover a lost approval without allocating another slot or resetting readiness.
TEST_F(LANSimulationRate, RepeatJoinCompletesAfterAnotherGuestLowersTheRate)
{
	LobbyPeer host(hostIP, 60), guest(guestIP, 60);
	LANGameInfo *room = host.GetMyGame();
	room->allowFallback(true);
	room->setSlot(2, OpenTestSlot());
	guest.requestJoin();
	const LANMessage join = guest.sent(LANMessage::MSG_REQUEST_JOIN_60HZ);
	host.receive(join, guestIP);
	ASSERT_EQ(guestIP, room->getIP(1));
	ASSERT_EQ(60, room->getSimulationRate());

	// Lose the first approval. An options broadcast cannot complete a pending join.
	host.receive(legacyJoin(), legacyIP);
	ASSERT_EQ(30, room->getSimulationRate());
	ASSERT_EQ(legacyIP, room->getIP(2));
	ASSERT_EQ(LANMessage::MSG_GAME_OPTIONS, host.sent(LANMessage::MSG_GAME_OPTIONS).messageType);
	guest.receive(host.sent(LANMessage::MSG_GAME_OPTIONS), hostIP);
	ASSERT_EQ(nullptr, guest.GetMyGame());
	room->getLANSlot(2)->setAccept();

	host.receive(join, guestIP);
	const LANMessage reply = host.sent(LANMessage::MSG_JOIN_ACCEPT);
	ASSERT_EQ(LANMessage::MSG_JOIN_ACCEPT, reply.messageType);
	ASSERT_EQ(guestIP, reply.GameJoined.playerIP);
	EXPECT_EQ(1, reply.GameJoined.slotPosition);
	EXPECT_EQ(LANMessage::legacySize(), reply.wireSize());
	EXPECT_TRUE(room->getLANSlot(2)->isAccepted());

	LANMessage invalid = reply;
	++invalid.GameJoined.roomSeed;
	EXPECT_FALSE(guest.acceptRate(invalid));
	invalid = reply;
	invalid.GameJoined.fallbackProfile = 0;
	EXPECT_FALSE(guest.acceptRate(invalid));
	ASSERT_TRUE(guest.acceptRate(reply));
	guest.enterRoom();
	EXPECT_EQ(30, guest.GetMyGame()->getSimulationRate());
	EXPECT_EQ(room->getCRCInterval(), guest.GetMyGame()->getCRCInterval());

	TheLAN = &guest;
	guest.RequestAccept();
	host.receive(guest.sent(LANMessage::MSG_SET_ACCEPT), guestIP);
	EXPECT_TRUE(host.ready);
	host.RequestGameStart();
	guest.receive(host.sent(LANMessage::MSG_GAME_START), hostIP);
	EXPECT_EQ(1, guest.starts);
}

// GeneralsX @bugfix Captain97r 27/12/2026 A new or mismatched 60 Hz request cannot use the retry path.
TEST_F(LANSimulationRate, RetryAfterFallbackRequiresTheSameRoomAndPlayer)
{
	LobbyPeer host(hostIP, 60), guest(guestIP, 60);
	LANGameInfo *room = host.GetMyGame();
	room->allowFallback(true);
	room->setSlot(2, OpenTestSlot());
	room->setSlot(3, OpenTestSlot());
	guest.requestJoin();
	const LANMessage join = guest.sent(LANMessage::MSG_REQUEST_JOIN_60HZ);
	host.receive(join, guestIP);
	host.receive(legacyJoin(), legacyIP);
	ASSERT_EQ(30, room->getSimulationRate());

	auto reject = [&](LANMessage msg, UnsignedInt ip) {
		host.receive(msg, ip);
		const LANMessage denial = host.sent(LANMessage::MSG_JOIN_DENY);
		ASSERT_EQ(LANMessage::MSG_JOIN_DENY, denial.messageType);
		EXPECT_EQ(ip, denial.GameNotJoined.playerIP);
		EXPECT_NE(LANMessage::MSG_JOIN_ACCEPT, host.sent(LANMessage::MSG_JOIN_ACCEPT).messageType);
		EXPECT_TRUE(room->getLANSlot(3)->isOpen());
	};
	reject(join, legacyIP);
	LANMessage other = join;
	++other.GameToJoin.roomSeed;
	reject(other, guestIP);
	other = join;
	other.GameToJoin.fallbackProfile = 0;
	reject(other, guestIP);
	other = join;
	other.GameToJoin.serial[0] = other.GameToJoin.serial[0] == '1' ? '2' : '1';
	reject(other, guestIP);
	other = join;
	other.name[0] = 'X';
	reject(other, guestIP);
	// GeneralsX @bugfix Captain97r 02/01/2027 Only the original capitalization of GuestPlayer1 identifies a retry.
	other.name[0] = 'g';
	reject(other, guestIP);
	room->setSlot(1, OpenTestSlot());
	reject(join, guestIP);
	EXPECT_TRUE(room->getLANSlot(1)->isOpen());
}

TEST_F(LANSimulationRate, FixedGuestPreventsFallback)
{
	LobbyPeer host(hostIP, 60), guest(guestIP, 60);
	LANGameInfo *room = host.GetMyGame();
	room->allowFallback(true);
	room->setSlot(2, OpenTestSlot());
	guest.requestJoin();
	LANMessage fixed = guest.sent(LANMessage::MSG_REQUEST_JOIN_60HZ);
	fixed.GameToJoin.fallbackProfile = 0;
	host.receive(fixed, guestIP);
	ASSERT_EQ(guestIP, room->getIP(1));
	EXPECT_FALSE(room->canFallBack());
	host.receive(legacyJoin(), legacyIP);
	EXPECT_EQ(LANAPI::RET_CRC_MISMATCH, host.sent(LANMessage::MSG_JOIN_DENY).GameNotJoined.reason);
	EXPECT_TRUE(room->getLANSlot(2)->isOpen());
	EXPECT_EQ(60, room->getSimulationRate());
}

TEST_F(LANSimulationRate, ExistingGuestFollowsOnlyAValidatedHostDowngrade)
{
	LobbyPeer host(hostIP, 60), guest(guestIP, 60);
	LANGameInfo *room = host.GetMyGame();
	room->allowFallback(true);
	// Maverick slots can be serialized and parsed without a localization service.
	for (Int i = 3; i < MAX_SLOTS; ++i)
		room->getLANSlot(i)->setState(SLOT_MAVERICK_AI);
	guest.requestJoin();
	host.receive(guest.sent(LANMessage::MSG_REQUEST_JOIN_60HZ), guestIP);
	ASSERT_EQ(guestIP, room->getIP(1));
	ASSERT_TRUE(room->canFallBack());
	guest.enterRoom();
	guest.GetMyGame()->allowFallback(true);
	guest.GetMyGame()->getLANSlot(1)->setAccept();

	host.receive(legacyJoin(), legacyIP);
	EXPECT_EQ(LANAPI::RET_GAME_FULL, host.sent(LANMessage::MSG_JOIN_DENY).GameNotJoined.reason);
	ASSERT_EQ(60, room->getSimulationRate());
	room->setSlot(2, OpenTestSlot());
	host.receive(legacyJoin(), legacyIP);
	ASSERT_EQ(legacyIP, room->getIP(2));
	ASSERT_EQ(30, room->getSimulationRate());
	EXPECT_EQ(networkCRCIntervalForRate(30), room->getCRCInterval());
	EXPECT_EQ(LANMessage::legacySize(), host.sent(LANMessage::MSG_JOIN_ACCEPT).wireSize());

	const LANMessage options = host.sent(LANMessage::MSG_GAME_OPTIONS);
	ASSERT_EQ(LANMessage::MSG_GAME_OPTIONS, options.messageType);
	EXPECT_EQ(hostIP, host.source(LANMessage::MSG_GAME_OPTIONS));
	guest.receive(options, legacyIP);
	LANMessage invalid = options;
	++invalid.GameOptions.roomSeed;
	guest.receive(invalid, hostIP);
	invalid = options;
	invalid.GameOptions.fallbackProfile = 0;
	guest.receive(invalid, hostIP);
	invalid = options;
	char *seed = std::strstr(invalid.GameOptions.options, "SD=1;");
	ASSERT_NE(nullptr, seed);
	seed[3] = '2';
	guest.receive(invalid, hostIP);
	invalid = options;
	invalid.GameOptions.options[0] = 0;
	guest.receive(invalid, hostIP);
	std::memset(invalid.GameOptions.options, 'x', sizeof(invalid.GameOptions.options));
	guest.receive(invalid, hostIP);
	EXPECT_EQ(60, guest.GetMyGame()->getSimulationRate());
	EXPECT_TRUE(guest.GetMyGame()->getLANSlot(1)->isAccepted());
	EXPECT_EQ(0, guest.optionUpdates);

	guest.receive(options, hostIP);
	ASSERT_EQ(30, guest.GetMyGame()->getSimulationRate());
	EXPECT_EQ(room->getCRCInterval(), guest.GetMyGame()->getCRCInterval());
	EXPECT_FALSE(guest.GetMyGame()->getLANSlot(1)->isAccepted());
	invalid = options;
	++invalid.GameOptions.roomSeed;
	guest.receive(invalid, hostIP);
	invalid = options;
	invalid.setSimulationRate(60);
	guest.receive(invalid, hostIP);
	EXPECT_EQ(1, guest.optionUpdates);
	EXPECT_EQ(30, guest.GetMyGame()->getSimulationRate());

	TheLAN = &host;
	host.RequestGameStart();
	const LANMessage start = host.sent(LANMessage::MSG_GAME_START);
	invalid = start;
	++invalid.StartTimer.roomSeed;
	guest.receive(invalid, hostIP);
	invalid = start;
	invalid.setSimulationRate(60);
	guest.receive(invalid, hostIP);
	EXPECT_EQ(0, guest.starts);
	guest.receive(start, hostIP);
	EXPECT_EQ(1, guest.starts);
}

// GeneralsX @bugfix Captain97r 28/12/2026 Exercise the real send loop at deterministic times without sleeping.
class TimedTransport : public Transport
{
public:
	using Transport::sendQueued;
	using Transport::sourceRetryWindowMs;

	// GeneralsX @fix Captain97r 28/12/2026 Read packed packet lengths by value for the queue assertions.
	Int queuedLength(Int index) const { return m_outBuffer[index].length; }
};

TEST_F(LANSimulationRate, FailedRoomDatagramsExpireFromTheirFirstFailure)
{
	auto transport = std::make_unique<TimedTransport>();
	constexpr UnsignedInt loopback = 0x7f000001;
	const UnsignedByte data[] = {1, 2, 3, 4};
	ASSERT_TRUE(transport->init(loopback, 0));
	transport->setLatency(false);
	// A zero destination port makes UDP::Write fail without sending anything to the network.
	ASSERT_TRUE(transport->queueSend(loopback, 0, data, sizeof(data)));
	ASSERT_TRUE(transport->queueSendFrom(loopback, loopback, 0, data, sizeof(data)));

	// Cross the clock rollover. Extra sends cannot exhaust or extend the retry window.
	constexpr UnsignedInt window = TimedTransport::sourceRetryWindowMs;
	constexpr UnsignedInt first = 0u - window / 2;
	for (Int i = 0; i < 4; ++i)
		EXPECT_FALSE(transport->sendQueued(first));
	ASSERT_GT(transport->queuedLength(1), 0);
	ASSERT_TRUE(transport->queueSendFrom(loopback, loopback, 0, data, sizeof(data)));
	EXPECT_FALSE(transport->sendQueued(first + window - 1));
	EXPECT_GT(transport->queuedLength(1), 0);
	EXPECT_FALSE(transport->sendQueued(first + window));
	EXPECT_GT(transport->queuedLength(0), 0);
	EXPECT_EQ(0, transport->queuedLength(1));
	EXPECT_GT(transport->queuedLength(2), 0);

	// Reusing the expired slot starts a fresh window independent of the other packet.
	ASSERT_TRUE(transport->queueSendFrom(loopback, loopback, 0, data, sizeof(data)));
	EXPECT_FALSE(transport->sendQueued(first + window));
	EXPECT_FALSE(transport->sendQueued(first + 2 * window - 1));
	EXPECT_GT(transport->queuedLength(1), 0);
	EXPECT_EQ(0, transport->queuedLength(2));
}

TEST_F(LANSimulationRate, PendingRoomRetriesLeaveSpaceForDiscovery)
{
	auto transport = std::make_unique<Transport>();
	constexpr UnsignedInt loopback = 0x7f000001;
	const UnsignedByte data[] = {1, 2, 3, 4};
	ASSERT_TRUE(transport->init(loopback, 0));
	transport->setLatency(false);
	Int queued = 0;
	while (queued < MAX_MESSAGES && transport->queueSendFrom(loopback, loopback, 0, data, sizeof(data)))
		++queued;
	ASSERT_GT(queued, 0);
	ASSERT_LT(queued, MAX_MESSAGES);
	EXPECT_FALSE(transport->doSend());
	for (Int i = queued; i < MAX_MESSAGES; ++i)
		ASSERT_TRUE(transport->queueSend(loopback, 0, data, sizeof(data)));
	EXPECT_FALSE(transport->queueSend(loopback, 0, data, sizeof(data)));
}
} // namespace
