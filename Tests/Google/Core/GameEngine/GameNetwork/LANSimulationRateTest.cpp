/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "Precompiled/PreRTS.h"
#include <gtest/gtest.h>
#include <cstring>

#include "Common/GameState.h"
#include "Common/GlobalData.h"
#include "GameClient/MapUtil.h"
#include "GameNetwork/LANAPI.h"
#include "GameNetwork/LANAPICallbacks.h"

namespace {
// GeneralsX @feature Captain97r 12/12/2026 Exercise the LAN lobby without a socket or a running game.
struct SavedLobbyGlobals
{
	GlobalData *data = TheWritableGlobalData;
	GameState *gameState = TheGameState;
	MapCache *maps = TheMapCache;
	LANAPI *lan = TheLAN;
	~SavedLobbyGlobals()
	{
		TheWritableGlobalData = data;
		TheGameState = gameState;
		TheMapCache = maps;
		TheLAN = lan;
	}
};

class LobbyTransport : public Transport
{
public:
	LANMessage packets[LANMessage::MSG_REQUEST_JOIN_60HZ + 1]{};
	Bool update() override { return true; }
	Bool queueSend(UnsignedInt, UnsignedShort, const UnsignedByte *data, Int length) override
	{
		if (length != LANMessage::legacySize() && length != sizeof(LANMessage))
			return false;
		LANMessage message{};
		std::memcpy(&message, data, length);
		EXPECT_EQ(length, message.wireSize());
		packets[message.messageType] = message;
		return true;
	}
};

constexpr UnsignedInt hostIP = 0xc0000201, guestIP = 0xc0000202;

// An open slot normally fetches its label from the running game's localization service.
struct OpenTestSlot : LANGameSlot
{
	OpenTestSlot() { m_state = SLOT_OPEN; setAccept(); }
};

class LobbyPeer : public LANAPI
{
public:
	Int starts = 0;
	Bool ready = false;
	ReturnType result = RET_UNKNOWN;
	LobbyPeer(UnsignedInt ip, Int rate)
	{
		TheLAN = this;
		delete m_transport;
		m_transport = new LobbyTransport;
		m_localIP = ip;
		m_name = ip == hostIP ? L"HostPlayer01" : L"GuestPlayer1";
		ResetGameStartTimer();
		addGame(new LANGameInfo);
		m_games->enterGame();
		m_games->setName(L"C000020100000001");
		m_games->setMap("Maps\\Test\\Test.map");
		m_games->getLANSlot(0)->setState(SLOT_PLAYER, L"HostPlayer01", hostIP);
		m_games->setSlot(1, OpenTestSlot());
		m_games->setSimulationRate(rate);
		if (ip == hostIP)
			enterRoom();
	}
	void enterRoom()
	{
		m_currentGame = m_games;
		m_inLobby = false;
		if (m_localIP == guestIP)
			m_currentGame->getLANSlot(1)->setState(SLOT_PLAYER, m_name, guestIP);
	}
	void requestJoin() { RequestGameJoin(m_games, hostIP); }
	LANMessage sent(LANMessage::Type type) const { return static_cast<LobbyTransport *>(m_transport)->packets[type]; }
	void OnGameJoin(ReturnType ret, LANGameInfo *) override { result = ret; }
	void OnPlayerJoin(Int, UnicodeString) override {}
	void OnGameOptions(UnsignedInt, Int, AsciiString) override {}
	void OnAccept(UnsignedInt, Bool status) override { ready = status; }
	void OnGameStart() override { ++starts; }
	void checkMOTD() override {}
	void receive(const LANMessage &message, UnsignedInt from)
	{
		TheLAN = this;
		// Run the actual packet filter immediately, suppressing periodic discovery and timeouts.
		m_lastResendTime = timeGetTime();
		m_lastUpdate = m_lastResendTime - 201;
		m_games->setLastHeard(m_lastResendTime);
		m_games->setPlayerLastHeard(1, m_lastResendTime);
		auto &incoming = m_transport->m_inBuffer[0];
		incoming.addr = from;
		incoming.length = message.wireSize();
		std::memcpy(incoming.data, &message, incoming.length);
		m_transport->m_inBuffer[1].length = 0;
		update();
		EXPECT_EQ(0, incoming.length);
	}
};

TEST(LANSimulationRate, JoinReadyAndStartUseTheRoomRate)
{
	SavedLobbyGlobals restoreOnExit;
	GlobalData data;
	TheWritableGlobalData = &data;
	GameState gameState;
	TheGameState = &gameState;
	MapCache maps;
	TheMapCache = &maps;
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
} // namespace
