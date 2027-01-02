/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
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
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/crc.h"
#include "Common/GameState.h"
#include "Common/Registry.h"
#include "GameNetwork/LANAPI.h"
#include "GameNetwork/networkutil.h"
#include "Common/GlobalData.h"
#include "Common/RandomValue.h"
#include "GameClient/GameText.h"
#include "GameClient/MapUtil.h"
#include "Common/UserPreferences.h"
#include "Common/OptionPreferences.h"
#include "GameLogic/GameLogic.h"

#include "GameNetwork/LANInterfaceDevice.h"
#include <cstring>

static const UnsignedShort lobbyPort = 8086; ///< This is the UDP port used by all LANAPI communication

AsciiString GetMessageTypeString(UnsignedInt type);



const UnsignedInt LANAPI::s_resendDelta = 10 * 1000;	///< This is how often we announce ourselves to the world
/*
LANGame::LANGame()
{
	m_gameName = L"";

	int player;
	for (player = 0; player < MAX_SLOTS; ++player)
	{
		m_playerName[player] = L"";
		m_playerIP[player]= 0;
		m_playerAccepted[player] = false;
	}
	m_lastHeard = 0;
	m_inProgress = false;
	m_next = nullptr;
}
*/




LANAPI::LANAPI() : m_transport(nullptr)
{
	DEBUG_LOG(("LANAPI::LANAPI() - max game option size is %d, sizeof(LANMessage)=%d, MAX_LANAPI_PACKET_SIZE=%d",
		m_lanMaxOptionsLength, sizeof(LANMessage), MAX_LANAPI_PACKET_SIZE));

	m_lastResendTime = 0;
	//
	m_lobbyPlayers = nullptr;
	m_games = nullptr;
	m_name = L""; // safe default?
	m_pendingAction = ACT_NONE;
	m_expiration = 0;
	m_localIP = 0;
	m_inLobby = true;
	m_isInLANMenu = TRUE;
	m_currentGame = nullptr;
	m_broadcastAddr = INADDR_BROADCAST;
	m_directConnectRemoteIP = 0;
	m_actionTimeout = 5000; // ms
	m_lastUpdate = 0;
	m_lastPeerProbeTime = 0;
	m_transport = new Transport;
	m_isActive = TRUE;
}

LANAPI::~LANAPI()
{
	reset();
	delete m_transport;
}

void LANAPI::init()
{
	m_gameStartTime = 0;
	m_gameStartSeconds = 0;
	m_transport->reset();
#ifdef _WIN32
	m_transport->init(m_localIP, lobbyPort);
#else
	// GeneralsX @feature Mr. Meesseeks 11/07/2026 Bind to INADDR_ANY on POSIX to reliably receive broadcasts across interfaces.
	m_transport->init(INADDR_ANY, lobbyPort);
#endif
	m_transport->allowBroadcasts(true);

	m_pendingAction = ACT_NONE;
	m_expiration = 0;
	m_inLobby = true;
	m_isInLANMenu = TRUE;
	m_currentGame = nullptr;
	m_directConnectRemoteIP = 0;

	m_lastGameopt = "";

	// GeneralsX @feature sam27697 20/12/2026 Pick up the discovery peer list every time the LAN menus are entered,
	// so an edit of Options.ini applies without restarting the game.
	loadDiscoveryPeers();

#if TELL_COMPUTER_IDENTITY_IN_LAN_LOBBY
	char userName[UNLEN + 1];
	DWORD bufSize = ARRAY_SIZE(userName);
	if (GetUserNameA(userName, &bufSize))
	{
		m_userName.set(userName, bufSize - 1);
	}
	else
	{
		m_userName = "unknown";
	}

	char computerName[MAX_COMPUTERNAME_LENGTH + 1];
	bufSize = ARRAY_SIZE(computerName);
	if (GetComputerNameA(computerName, &bufSize))
	{
		m_hostName.set(computerName, bufSize - 1);
	}
	else
	{
		m_hostName = "unknown";
	}
#endif
}

void LANAPI::reset()
{
	if (m_inLobby)
	{
		LANMessage msg;
		fillInLANMessage( &msg );
		msg.messageType = LANMessage::MSG_REQUEST_LOBBY_LEAVE;
		sendMessage(&msg);
	}
	m_transport->update();

	LANGameInfo *theGame = m_games;
	LANGameInfo *deletableGame = nullptr;

	while (theGame)
	{
		deletableGame = theGame;
		theGame = theGame->getNext();
		delete deletableGame;
	}

	LANPlayer *thePlayer = m_lobbyPlayers;
	LANPlayer *deletablePlayer = nullptr;

	while (thePlayer)
	{
		deletablePlayer = thePlayer;
		thePlayer = thePlayer->getNext();
		delete deletablePlayer;
	}

	m_games = nullptr;
	m_lobbyPlayers = nullptr;
	m_directConnectRemoteIP = 0;
	m_pendingAction = ACT_NONE;
	m_expiration = 0;
	m_inLobby = true;
	m_isInLANMenu = TRUE;
	m_currentGame = nullptr;

}

// GeneralsX @feature Captain97r 12/12/2026 Advertise a flexible room in the legacy envelope.
// Fixed clients stop at the options terminator. Never shorten an options string to make room.
static constexpr char fallbackOffer[] = "GX60";

void LANMessage::offerFallback()
{
	const size_t offset = sizeof(GameInfo.options) - sizeof(fallbackOffer) - sizeof(native60Profile);
	if (!std::memchr(GameInfo.options, 0, offset))
		return;

	std::memcpy(GameInfo.options + offset, fallbackOffer, sizeof(fallbackOffer));
	std::memcpy(GameInfo.options + offset + sizeof(fallbackOffer), &native60Profile, sizeof(native60Profile));
	setSimulationRate(BaseFps);
}

Int LANMessage::advertisedSimulationRate(Int length) const
{
	if (length != legacySize())
		return length == sizeof(LANMessage) && simulationProfile == native60Profile ? 60 : 0;

	if (messageType == MSG_GAME_ANNOUNCE)
	{
		const size_t offset = sizeof(GameInfo.options) - sizeof(fallbackOffer) - sizeof(native60Profile);
		if (std::memchr(GameInfo.options, 0, offset) &&
			std::memcmp(GameInfo.options + offset, fallbackOffer, sizeof(fallbackOffer)) == 0)
		{
			uint32_t profile;
			std::memcpy(&profile, GameInfo.options + offset + sizeof(fallbackOffer), sizeof(profile));
			return profile == native60Profile ? 60 : 0;
		}
	}
	return BaseFps;
}

void LANAPI::sendMessage(LANMessage *msg, UnsignedInt ip, Bool fixed60, UnsignedInt replyFrom)
{
	if (msg->messageType == LANMessage::MSG_GAME_ANNOUNCE && !fixed60 && m_currentGame && m_currentGame->canFallBack())
		msg->offerFallback();

	// GeneralsX @bugfix Captain97r 27/12/2026 Room controls must come from the address recorded in the player's slot.
	// Keep discovery and join traffic routable over all interfaces.
	const Bool roomControl = m_currentGame && !m_inLobby && (
		msg->messageType == LANMessage::MSG_GAME_OPTIONS
		|| msg->messageType == LANMessage::MSG_GAME_START
		|| msg->messageType == LANMessage::MSG_GAME_START_TIMER
		|| msg->messageType == LANMessage::MSG_REQUEST_GAME_LEAVE
		|| msg->messageType == LANMessage::MSG_SET_ACCEPT
		|| msg->messageType == LANMessage::MSG_MAP_AVAILABILITY
		|| msg->messageType == LANMessage::MSG_CHAT
		|| msg->messageType == LANMessage::MSG_INACTIVE);
	const UnsignedInt sourceIP = roomControl ? m_localIP : 0;

	if (ip != 0)
	{
		// GeneralsX @build GitHubCopilot 11/04/2026 Instrument direct LAN sends for cross-platform diagnostics.
		Bool queued = m_transport->queueSendFrom(sourceIP, ip, lobbyPort, (unsigned char *)msg, msg->wireSize());
		DEBUG_LOG(("LANAPI::sendMessage - direct type=%s dst=%d.%d.%d.%d:%d queued=%d",
			GetMessageTypeString(msg->messageType).str(), PRINTF_IP_AS_4_INTS(ip), lobbyPort, queued));
		(void)queued;
		// GeneralsX @bugfix Captain97r 27/12/2026 Direct Connect only accepts a reply from the address the guest entered.
		// A wildcard socket can pick a different source. Keep that reply for guests using the alternate interface.
		if (replyFrom)
		{
#ifndef _WIN32
			UnsignedInt addresses[2];
			if (LANInterfaceDevice::getLocalHostAddresses(addresses, ARRAY_SIZE(addresses)) > 1)
				m_transport->queueSendFrom(replyFrom, ip, lobbyPort, reinterpret_cast<const UnsignedByte *>(msg), msg->wireSize());
#endif
			return;
		}
		// GeneralsX @bugfix Captain97r 12/12/2026 A reply tailored to a specific browser must not overwrite other listings.
		if (fixed60 && msg->messageType == LANMessage::MSG_GAME_ANNOUNCE)
			return;
		/* 		fprintf(stderr, "[LAN86] send direct type=%u dst=%d.%d.%d.%d:%d queued=%d\n",
			msg->messageType, PRINTF_IP_AS_4_INTS(ip), lobbyPort, queued); */
	}
	// GeneralsX @bugfix GitHubCopilot 12/04/2026 Prefer directed fan-out for in-game state/control packets to avoid cross-platform broadcast loss.
	const Bool shouldUseDirectedFanout = roomControl || (m_currentGame && m_currentGame->getIsDirectConnect());

	if (shouldUseDirectedFanout)
	{
		Int localSlot = m_currentGame->getLocalSlotNum();
		Bool sentAny = FALSE;
		for (Int i = 0; i < MAX_SLOTS; ++i)
		{
			if (i != localSlot) {
				GameSlot *slot = m_currentGame->getSlot(i);
				if ((slot != nullptr) && (slot->isHuman())) {
					// GeneralsX @build GitHubCopilot 11/04/2026 Instrument direct-connect fan-out sends.
					Bool queued = m_transport->queueSendFrom(sourceIP, slot->getIP(), lobbyPort, (unsigned char *)msg, msg->wireSize());
					sentAny = TRUE;
					(void)queued;
					/* 					fprintf(stderr, "[LAN86] send directed-fanout type=%s dst=%d.%d.%d.%d:%d queued=%d\n",
						GetMessageTypeString(msg->messageType).str(), PRINTF_IP_AS_4_INTS(slot->getIP()), lobbyPort, queued);
					fflush(stderr); */
				}
			}
		}

		if (!sentAny)
		{
			Bool queued = m_transport->queueSend(m_broadcastAddr, lobbyPort, (unsigned char *)msg, msg->wireSize());
			(void)queued;
			/* 			fprintf(stderr, "[LAN86] send directed-fanout-fallback-broadcast type=%s dst=%d.%d.%d.%d:%d local=%d.%d.%d.%d queued=%d\n",
				GetMessageTypeString(msg->messageType).str(), PRINTF_IP_AS_4_INTS(m_broadcastAddr), lobbyPort, PRINTF_IP_AS_4_INTS(m_localIP), queued);
			fflush(stderr); */
		}
	}
	else
	{
		// GeneralsX @feature GitHubCopilot 12/04/2026 Send discovery/control broadcast packets to interface subnet broadcast addresses before global broadcast.
		// GeneralsX @bugfix Mr. Meesseeks 29/09/2026 Fan out discovery broadcasts (locations/announcements) to ALL active subnets
		// so games can be discovered regardless of which interface (Ethernet or Wi-Fi) is selected.
		UnsignedInt broadcastFilterIP = m_localIP;
		if (msg != nullptr && (
			msg->messageType == LANMessage::MSG_REQUEST_LOCATIONS
			|| msg->messageType == LANMessage::MSG_GAME_ANNOUNCE
			|| msg->messageType == LANMessage::MSG_LOBBY_ANNOUNCE))
		{
			broadcastFilterIP = 0; // Gather broadcast addrs for all active subnets
		}

		Bool sentAny = FALSE;
		UnsignedInt subnetBroadcasts[8];
		Int subnetCount = LANInterfaceDevice::getSubnetBroadcastAddresses(broadcastFilterIP, subnetBroadcasts, ARRAY_SIZE(subnetBroadcasts));
		for (Int i = 0; i < subnetCount; ++i)
		{
			UnsignedInt dst = subnetBroadcasts[i];
			Bool queued = m_transport->queueSend(dst, lobbyPort, (unsigned char *)msg, msg->wireSize());
			sentAny = TRUE;
			(void)queued;
			/* 			fprintf(stderr, "[LAN86] send subnet-broadcast type=%s dst=%d.%d.%d.%d:%d local=%d.%d.%d.%d queued=%d\n",
				GetMessageTypeString(msg->messageType).str(), PRINTF_IP_AS_4_INTS(dst), lobbyPort, PRINTF_IP_AS_4_INTS(m_localIP), queued);
			fflush(stderr); */
		}
		if (!sentAny)
		{
			Bool queued = m_transport->queueSend(m_broadcastAddr, lobbyPort, (unsigned char *)msg, msg->wireSize());
			(void)queued;
			/* 			fprintf(stderr, "[LAN86] send broadcast type=%s dst=%d.%d.%d.%d:%d local=%d.%d.%d.%d queued=%d\n",
				GetMessageTypeString(msg->messageType).str(), PRINTF_IP_AS_4_INTS(m_broadcastAddr), lobbyPort, PRINTF_IP_AS_4_INTS(m_localIP), queued);
			fflush(stderr); */
		}

		// GeneralsX @feature sam27697 20/12/2026 Broadcasts do not cross layer 3 tunnels (WireGuard, Tailscale),
		// so every broadcast lobby packet also goes to the configured discovery peers by unicast (issue #432).
		sendToDiscoveryPeers(msg, ip);
	}
}

// GeneralsX @feature sam27697 20/12/2026 Read the discovery peer list from the user options (issue #432).
void LANAPI::loadDiscoveryPeers()
{
	OptionPreferences optionPrefs;
	const AsciiString peerList = optionPrefs.getLANDiscoveryPeers();
	const Int count = m_discoveryPeers.parse(peerList.str());
	m_lastPeerProbeTime = 0;
	DEBUG_LOG(("LANAPI::loadDiscoveryPeers - %d discovery peer(s) from '%s'", count, peerList.str()));
	(void)count;
}

// GeneralsX @feature sam27697 20/12/2026 Send a lobby packet to each discovery peer by unicast (issue #432).
// skipIP is a destination that already got this packet directly; our own addresses are never a peer.
void LANAPI::sendToDiscoveryPeers(LANMessage *msg, UnsignedInt skipIP)
{
	if (msg == nullptr)
	{
		return;
	}

	const Int peerCount = m_discoveryPeers.getCount();
	for (Int i = 0; i < peerCount; ++i)
	{
		const UnsignedInt peerIP = m_discoveryPeers.getPeer(i);
		if (peerIP == skipIP || peerIP == m_localIP || LANInterfaceDevice::isLocalHostAddress(peerIP))
		{
			continue;
		}

		Bool queued = m_transport->queueSend(peerIP, lobbyPort, (unsigned char *)msg, msg->wireSize());
		DEBUG_LOG(("LANAPI::sendToDiscoveryPeers - type=%s dst=%d.%d.%d.%d:%d queued=%d",
			GetMessageTypeString(msg->messageType).str(), PRINTF_IP_AS_4_INTS(peerIP), lobbyPort, queued));
		(void)queued;
	}
}

// GeneralsX @feature sam27697 20/12/2026 Ask each discovery peer where it is (issue #432). The peer answers the
// sender directly, so its lobby presence or hosted game stays listed here even when the peer has no peer list
// of its own and its periodic announcements only go out as broadcasts.
void LANAPI::probeDiscoveryPeers()
{
	if (m_discoveryPeers.getCount() == 0)
	{
		return;
	}

	LANMessage msg;
	msg.messageType = LANMessage::MSG_REQUEST_LOCATIONS;
	fillInLANMessage( &msg );
	sendToDiscoveryPeers(&msg, 0);
}


AsciiString GetMessageTypeString(UnsignedInt type)
{
	AsciiString returnString;

	switch (type)
	{
		case LANMessage::MSG_REQUEST_LOCATIONS:
			returnString.format( "Request Locations (%d)",type);
			break;
		case LANMessage::MSG_GAME_ANNOUNCE:
			returnString.format("Game Announce (%d)",type);
			break;
		case LANMessage::MSG_LOBBY_ANNOUNCE:
			returnString.format("Lobby Announce (%d)",type);
			break;
		case LANMessage::MSG_REQUEST_JOIN_60HZ:
			returnString = "REQUEST_JOIN_60HZ";
			break;
		case LANMessage::MSG_REQUEST_JOIN:
			returnString.format("Request Join (%d)",type);
			break;
		case LANMessage::MSG_JOIN_ACCEPT:
			returnString.format("Join Accept (%d)",type);
			break;
		case LANMessage::MSG_JOIN_DENY:
			returnString.format("Join Deny (%d)",type);
			break;
		case LANMessage::MSG_REQUEST_GAME_LEAVE:
			returnString.format("Request Game Leave (%d)",type);
			break;
		case LANMessage::MSG_REQUEST_LOBBY_LEAVE:
			returnString.format("Request Lobby Leave (%d)",type);
			break;
		case LANMessage::MSG_SET_ACCEPT:
			returnString.format("Set Accept(%d)",type);
			break;
		case LANMessage::MSG_CHAT:
			returnString.format("Chat (%d)",type);
			break;
		case LANMessage::MSG_GAME_START:
			returnString.format("Game Start (%d)",type);
			break;
		case LANMessage::MSG_GAME_START_TIMER:
			returnString.format("Game Start Timer (%d)",type);
			break;
		case LANMessage::MSG_GAME_OPTIONS:
			returnString.format("Game Options (%d)",type);
			break;
		case LANMessage::MSG_REQUEST_GAME_INFO:
			returnString.format("Request GameInfo (%d)", type);
			break;
		case LANMessage::MSG_INACTIVE:
			returnString.format("Inactive (%d)", type);
			break;
		default:
			returnString.format("Unknown Message (%d)",type);
	}
	return returnString;
}


void LANAPI::checkMOTD()
{
#if defined(RTS_DEBUG)
	if (TheGlobalData->m_useLocalMOTD)
	{
		// for a playtest, let's log some play statistics, eh?
		if (TheGlobalData->m_playStats <= 0)
			TheWritableGlobalData->m_playStats = 30;

		static UnsignedInt oldMOTDCRC = 0;
		UnsignedInt newMOTDCRC = 0;
		AsciiString asciiMOTD;
		char buf[4096];
		FILE *fp = fopen(TheGlobalData->m_MOTDPath.str(), "r");
		Int len;
		if (fp)
		{
			while( (len = fread(buf, 1, 4096, fp)) > 0 )
			{
				buf[len] = 0;
				asciiMOTD.concat(buf);
			}
			fclose(fp);
			CRC crcObj;
			crcObj.computeCRC(asciiMOTD.str(), asciiMOTD.getLength());
			newMOTDCRC = crcObj.get();
		}

		if (oldMOTDCRC != newMOTDCRC)
		{
			// different MOTD... display it
			oldMOTDCRC = newMOTDCRC;
			AsciiString line;
			while (asciiMOTD.nextToken(&line, "\n"))
			{
				if (line.getCharAt(line.getLength()-1) == '\r')
					line.removeLastChar();	// there is a trailing '\r'

				if (line.isEmpty())
				{
					line = " ";
				}

				UnicodeString uniLine;
				uniLine.translate(line);
				OnChat( L"MOTD", 0, uniLine, LANCHAT_SYSTEM );
			}
		}
	}
#endif
}

// GeneralsX @feature Captain97r 12/12/2026 A host may lower the lobby rate once, before the match starts.
static Bool acceptRoomPacket(const LANMessage &msg, Int rate, UnsignedInt senderIP, LANGameInfo &room)
{
	switch (msg.messageType)
	{
	case LANMessage::MSG_GAME_OPTIONS:
	{
		const auto &options = msg.GameOptions;
		if (!std::memchr(options.options, 0, sizeof(options.options)))
			return false;
		const Bool stamped = options.fallbackProfile == LANMessage::native60Profile;
		if (stamped && options.roomSeed != room.getSeed())
			return false;
		if (rate == room.getSimulationRate())
			return true;
		if (!stamped || rate != BaseFps || !room.canFallBack() || senderIP != room.getHostIP())
			return false;

		// Validate the full options before committing the change. A later refresh can retry a lost update.
		LANGameInfo candidate;
		if (!ParseAsciiStringToGameInfo(&candidate, options.options, BaseFps) ||
			candidate.getSeed() != room.getSeed() || candidate.getHostIP() != senderIP)
			return false;

		room.setSimulationRate(BaseFps);
		room.setCRCInterval(candidate.getCRCInterval(), GameInfo::retailCRCInterval);
		room.resetAccepted();
		return true;
	}
	case LANMessage::MSG_GAME_START_TIMER:
	case LANMessage::MSG_GAME_START:
		if (msg.StartTimer.fallbackProfile == LANMessage::native60Profile && msg.StartTimer.roomSeed != room.getSeed())
			return false;
		break;
	case LANMessage::MSG_SET_ACCEPT:
	case LANMessage::MSG_MAP_AVAILABILITY:
	case LANMessage::MSG_REQUEST_GAME_LEAVE:
	case LANMessage::MSG_INACTIVE:
		break;
	default:
		return true;
	}
	return rate == room.getSimulationRate();
}

extern Bool LANbuttonPushed;
extern Bool LANSocketErrorDetected;
void LANAPI::update()
{
	if(LANbuttonPushed)
		return;
	static const UnsignedInt LANAPIUpdateDelay = 200;
	UnsignedInt now = timeGetTime();

	if( now > m_lastUpdate + LANAPIUpdateDelay)
	{
		m_lastUpdate = now;
	}
	else
	{
		return;
	}

	// Let the UDP socket breathe
	if ((m_transport->update() == FALSE) && (LANSocketErrorDetected == FALSE)) {
		if (m_isInLANMenu == TRUE) {
			LANSocketErrorDetected = TRUE;
			/* 			fprintf(stderr, "[LAN86] LANAPI::update transport update failed while in LAN menu local=%d.%d.%d.%d\n",
				PRINTF_IP_AS_4_INTS(m_localIP));
			fflush(stderr); */
		}
	}

	// Handle any new messages
	for (size_t i = 0; i < ARRAY_SIZE(m_transport->m_inBuffer) && !LANbuttonPushed; ++i)
	{
		if (m_transport->m_inBuffer[i].length > 0)
		{
			// Process the new message
			UnsignedInt senderIP = m_transport->m_inBuffer[i].addr;
			// GeneralsX @bugfix Mr. Meesseeks 29/09/2026 Ignore self-echo from any active local interface on multi-homed hosts
			// (prevents creating duplicate local ghost players and 'Duplicate name already in game' errors).
			if (senderIP == m_localIP || LANInterfaceDevice::isLocalHostAddress(senderIP))
			{
				/* 				fprintf(stderr, "[LAN86] recv self-echo type=%u (%s) from %d.%d.%d.%d ignored\n",
					((LANMessage *)(m_transport->m_inBuffer[i].data))->messageType,
					GetMessageTypeString(((LANMessage *)(m_transport->m_inBuffer[i].data))->messageType).str(),
					PRINTF_IP_AS_4_INTS(senderIP));
				fflush(stderr); */
				m_transport->m_inBuffer[i].length = 0;
				continue;
			}

			// GeneralsX @feature Captain97r 12/12/2026 Decode the profile by datagram length, never by stale bytes in the receive buffer.
			const Int length = m_transport->m_inBuffer[i].length;
			if (length != LANMessage::legacySize() && length != sizeof(LANMessage))
			{
				m_transport->m_inBuffer[i].length = 0;
				continue;
			}
			LANMessage *msg = (LANMessage *)(m_transport->m_inBuffer[i].data);
			const Int rate = msg->advertisedSimulationRate(length);
			if (m_currentGame && !acceptRoomPacket(*msg, rate, senderIP, *m_currentGame))
			{
				m_transport->m_inBuffer[i].length = 0;
				continue;
			}
			/* 			fprintf(stderr, "[LAN86] recv type=%s (%u) len=%d from %d.%d.%d.%d local=%d.%d.%d.%d\n",
				GetMessageTypeString(msg->messageType).str(), msg->messageType, m_transport->m_inBuffer[i].length,
				PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(m_localIP));
			fflush(stderr); */
			//DEBUG_LOG(("LAN message type %s from %ls (%s@%s)", GetMessageTypeString(msg->messageType).str(),
			//	msg->name, msg->userName, msg->hostName));
			switch (msg->messageType)
			{
				// Location specification
			case LANMessage::MSG_REQUEST_LOCATIONS:		// Hey, where is everybody?
				DEBUG_LOG(("LANAPI::update - got a MSG_REQUEST_LOCATIONS from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleRequestLocations(msg, senderIP, rate);
				break;
			case LANMessage::MSG_GAME_ANNOUNCE:				// Here someone is, and here's his game info!
				DEBUG_LOG(("LANAPI::update - got a MSG_GAME_ANNOUNCE from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleGameAnnounce(msg, senderIP, rate);
				break;
			case LANMessage::MSG_LOBBY_ANNOUNCE:			// Hey, I'm in the lobby!
				DEBUG_LOG(("LANAPI::update - got a MSG_LOBBY_ANNOUNCE from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleLobbyAnnounce( msg, senderIP );
				break;
			case LANMessage::MSG_REQUEST_GAME_INFO:
				DEBUG_LOG(("LANAPI::update - got a MSG_REQUEST_GAME_INFO from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleRequestGameInfo(msg, senderIP, rate);
				break;

				// Joining games
			case LANMessage::MSG_REQUEST_JOIN_60HZ:
			case LANMessage::MSG_REQUEST_JOIN:				// Let me in!  Let me in!
				DEBUG_LOG(("LANAPI::update - got a MSG_REQUEST_JOIN from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleRequestJoin(msg, senderIP, rate);
				break;
			case LANMessage::MSG_JOIN_ACCEPT:					// Okay, you can join.
				DEBUG_LOG(("LANAPI::update - got a MSG_JOIN_ACCEPT from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleJoinAccept(msg, senderIP, rate);
				break;
			case LANMessage::MSG_JOIN_DENY:						// Go away!  We don't want any!
				DEBUG_LOG(("LANAPI::update - got a MSG_JOIN_DENY from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleJoinDeny( msg, senderIP );
				break;

				// Leaving games, lobby
			case LANMessage::MSG_REQUEST_GAME_LEAVE:				// I'm outa here!
				DEBUG_LOG(("LANAPI::update - got a MSG_REQUEST_GAME_LEAVE from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleRequestGameLeave( msg, senderIP );
				break;
			case LANMessage::MSG_REQUEST_LOBBY_LEAVE:				// I'm outa here!
				DEBUG_LOG(("LANAPI::update - got a MSG_REQUEST_LOBBY_LEAVE from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleRequestLobbyLeave( msg, senderIP );
				break;

				// Game options, chat, etc
			case LANMessage::MSG_SET_ACCEPT:					// I'm cool with everything as is.
				handleSetAccept( msg, senderIP );
				break;
			case LANMessage::MSG_MAP_AVAILABILITY:		// Map status
				handleHasMap( msg, senderIP );
				break;
			case LANMessage::MSG_CHAT:								// Just spouting my mouth off.
				handleChat( msg, senderIP );
				break;
			case LANMessage::MSG_GAME_START:					// Hold on; we're starting!
				handleGameStart( msg, senderIP );
				break;
			case LANMessage::MSG_GAME_START_TIMER:
				handleGameStartTimer( msg, senderIP );
				break;
			case LANMessage::MSG_GAME_OPTIONS:				// Here's some info about the game.
				DEBUG_LOG(("LANAPI::update - got a MSG_GAME_OPTIONS from %d.%d.%d.%d", PRINTF_IP_AS_4_INTS(senderIP)));
				handleGameOptions( msg, senderIP );
				break;
			case LANMessage::MSG_INACTIVE:		// someone is telling us that we're inactive.
				handleInActive( msg, senderIP );
				break;

			default:
				DEBUG_LOG(("Unknown LAN message type %d", msg->messageType));
				/* 				fprintf(stderr, "[LAN86] recv unknown type=%u from %d.%d.%d.%d\n",
					msg->messageType, PRINTF_IP_AS_4_INTS(senderIP)); */
			}

			// Mark it as read
			m_transport->m_inBuffer[i].length = 0;
		}
		else
		{
			break;
		}
	}
	if(LANbuttonPushed)
		return;
	// Send out periodic I'm Here messages
	if (now > s_resendDelta + m_lastResendTime)
	{
		m_lastResendTime = now;
		/* 		fprintf(stderr, "[LAN86] periodic resend tick local=%d.%d.%d.%d inLobby=%d currentGame=%d amHost=%d\n",
			PRINTF_IP_AS_4_INTS(m_localIP), m_inLobby, (m_currentGame != nullptr), AmIHost()); */

		if (m_inLobby)
		{
			/* 			fprintf(stderr, "[LAN86] periodic action=RequestSetName lobby\n"); */
			RequestSetName(m_name);
		}
		else if (m_currentGame && !m_currentGame->isGameInProgress())
		{
			if (AmIHost())
			{
				/* 				fprintf(stderr, "[LAN86] periodic action=host-announce/options\n"); */
				RequestGameOptions( GenerateGameOptionsString(), true );
				RequestGameAnnounce();
			}
			else
			{
				/* 				fprintf(stderr, "[LAN86] periodic action=joiner-hello\n"); */
#if TELL_COMPUTER_IDENTITY_IN_LAN_LOBBY
				AsciiString text;
				text.format("User=%s", m_userName.str());
				RequestGameOptions( text, true );
				text.format("Host=%s", m_hostName.str());
				RequestGameOptions( text, true );
#endif
				RequestGameOptions( "HELLO", false );
			}
		}
		else if (m_currentGame)
		{
			// game is in progress - RequestGameAnnounce will check if we should send it
			RequestGameAnnounce();
		}
	}

	// GeneralsX @feature sam27697 20/12/2026 While in the lobby, keep asking the discovery peers where they are.
	// This runs on its own timer because handleRequestLocations() restarts m_lastResendTime (issue #432).
	if (m_inLobby && m_pendingAction == ACT_NONE && m_discoveryPeers.getCount() > 0
		&& now > s_resendDelta + m_lastPeerProbeTime)
	{
		m_lastPeerProbeTime = now;
		probeDiscoveryPeers();
	}

	Bool playerListChanged = false;
	Bool gameListChanged = false;

	// Weed out people we haven't heard from in a while
	LANPlayer *player = m_lobbyPlayers;
	while (player)
	{
		if (player->getLastHeard() + s_resendDelta*2 < now)
		{
			// He's gone!
			removePlayer(player);
			LANPlayer *nextPlayer = player->getNext();
			delete player;
			player = nextPlayer;
			playerListChanged = true;
		}
		else
		{
			player = player->getNext();
		}
	}

	// Weed out people we haven't heard from in a while
	LANGameInfo *game = m_games;
	while (game)
	{
		// GeneralsX @bugfix Captain97r 28/12/2026 Keep the requested room until the join completes or times out.
		const Bool pendingJoin = m_pendingAction == ACT_JOIN && game->getHostIP() == m_joinHost && game->getName() == m_joinName;
		if (game != m_currentGame && !pendingJoin && game->getLastHeard() + s_resendDelta*2 < now)
		{
			// He's gone!
			// GeneralsX @build GitHubCopilot 12/04/2026 Trace lobby-game pruning to verify whether hosts disappear due to hearbeat expiry.
			/* 			fprintf(stderr, "[LAN86] prune game host=%d.%d.%d.%d name=%ls lastHeard=%u now=%u delta=%u\n",
				PRINTF_IP_AS_4_INTS(game->getHostIP()), game->getName().str(), game->getLastHeard(), now, s_resendDelta * 2); */
			removeGame(game);
			LANGameInfo *nextGame = game->getNext();
			delete game;
			game = nextGame;
			gameListChanged = true;
		}
		else
		{
			game = game->getNext();
		}
	}
	if ( m_currentGame && !m_currentGame->isGameInProgress() )
	{
		if ( !AmIHost() && (m_currentGame->getLastHeard() + s_resendDelta*16 < now) )
		{
			// We haven't heard from the host in a while.  Bail.
			// Actually, fake a host leaving message. :)
			LANMessage msg;
			fillInLANMessage( &msg );
			msg.messageType = LANMessage::MSG_REQUEST_GAME_LEAVE;
			// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
			CopyWcharToWindowsWideChar(msg.name, m_currentGame->getPlayerName(0).str(), ARRAY_SIZE(msg.name) - 1);
			handleRequestGameLeave(&msg, m_currentGame->getIP(0));
			UnicodeString text;
			text = TheGameText->fetch("LAN:HostNotResponding");
			OnChat(UnicodeString::TheEmptyString, m_localIP, text, LANCHAT_SYSTEM);
		}
		else if ( AmIHost() )
		{
			// Check each player for timeouts
			for (int p=1; p<MAX_SLOTS; ++p)
			{
				if (m_currentGame->getIP(p) && m_currentGame->getPlayerLastHeard(p) + s_resendDelta*8 < now)
				{
					LANMessage msg;
					fillInLANMessage( &msg );
					UnicodeString theStr;
					theStr.format(TheGameText->fetch("LAN:PlayerDropped"), m_currentGame->getPlayerName(p).str());
					msg.messageType = LANMessage::MSG_REQUEST_GAME_LEAVE;
					// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
					CopyWcharToWindowsWideChar(msg.name, m_currentGame->getPlayerName(p).str(), ARRAY_SIZE(msg.name) - 1);
					handleRequestGameLeave(&msg, m_currentGame->getIP(p));
					OnChat(UnicodeString::TheEmptyString, m_localIP, theStr, LANCHAT_SYSTEM);
				}
			}
		}
	}

	if (playerListChanged)
	{
		OnPlayerList(m_lobbyPlayers);
	}

	if (gameListChanged)
	{
		OnGameList(m_games);
	}

	// Time out old actions
	if (m_pendingAction != ACT_NONE && now > m_expiration)
	{
		switch (m_pendingAction)
		{
		case ACT_JOIN:
			// GeneralsX @build GitHubCopilot 12/04/2026 Surface join timeout details to stderr for LAN/direct-connect diagnostics.
			/* 			fprintf(stderr, "[LAN86] action timeout action=ACT_JOIN local=%d.%d.%d.%d remote=%d.%d.%d.%d currentGame=%ls\n",
				PRINTF_IP_AS_4_INTS(m_localIP), PRINTF_IP_AS_4_INTS(m_directConnectRemoteIP),
				(m_currentGame != nullptr) ? m_currentGame->getName().str() : L"<null>"); */
			OnGameJoin(RET_TIMEOUT, nullptr);
			m_pendingAction = ACT_NONE;
			m_currentGame = nullptr;
			m_inLobby = true;
			break;
		case ACT_LEAVE:
			OnPlayerLeave(m_name);
			m_pendingAction = ACT_NONE;
			m_currentGame = nullptr;
			m_inLobby = true;
			break;
		case ACT_JOINDIRECTCONNECT:
			/* 			fprintf(stderr, "[LAN86] action timeout action=ACT_JOINDIRECTCONNECT local=%d.%d.%d.%d remote=%d.%d.%d.%d\n",
				PRINTF_IP_AS_4_INTS(m_localIP), PRINTF_IP_AS_4_INTS(m_directConnectRemoteIP)); */
			OnGameJoin(RET_TIMEOUT, nullptr);
			m_pendingAction = ACT_NONE;
			m_currentGame = nullptr;
			m_inLobby = true;
			break;
		default:
			m_pendingAction = ACT_NONE;
		}
	}

	// send out "game starting" messages
	if ( m_gameStartTime && m_gameStartSeconds && m_gameStartTime <= now )
	{
		// m_gameStartTime is when the next message goes out
		// m_gameStartSeconds is how many seconds remain in the message

		RequestGameStartTimer( m_gameStartSeconds );
	}
	else if (m_gameStartTime && m_gameStartTime <= now)
	{
//		DEBUG_LOG(("m_gameStartTime=%d, now=%d, m_gameStartSeconds=%d", m_gameStartTime, now, m_gameStartSeconds));
		ResetGameStartTimer();
		RequestGameStart();
	}

	// Check for an MOTD every few seconds
	static UnsignedInt lastMOTDCheck = 0;
	static const UnsignedInt motdInterval = 30000;
	if (now > lastMOTDCheck + motdInterval)
	{
		checkMOTD();
		lastMOTDCheck = now;
	}
}

// Request functions generate network traffic
void LANAPI::RequestLocations()
{
	LANMessage msg;
	msg.messageType = LANMessage::MSG_REQUEST_LOCATIONS;
	fillInLANMessage( &msg );
	// GeneralsX @build GitHubCopilot 11/04/2026 Trace LAN discovery probes emitted by this client.
	/* 	fprintf(stderr, "[LAN86] RequestLocations local=%d.%d.%d.%d broadcast=%d.%d.%d.%d port=%d\n",
		PRINTF_IP_AS_4_INTS(m_localIP), PRINTF_IP_AS_4_INTS(m_broadcastAddr), lobbyPort);
	fflush(stderr); */
	sendMessage(&msg);
}

void LANAPI::RequestGameJoin( LANGameInfo *game, UnsignedInt ip /* = 0 */ )
{
	if ((m_pendingAction != ACT_NONE) && (m_pendingAction != ACT_JOINDIRECTCONNECT))
	{
		OnGameJoin( RET_BUSY, nullptr );
		return;
	}

	if (!game)
	{
		OnGameJoin( RET_GAME_GONE, nullptr );
		return;
	}

	// GeneralsX @feature Captain97r 12/12/2026 The local preference affects hosting only.
	if (!game->getSimulationRate())
	{
		m_pendingAction = ACT_NONE;
		m_expiration = 0;
		m_directConnectRemoteIP = 0;
		OnGameJoin(RET_SIMULATION_MISMATCH, nullptr);
		return;
	}

	LANMessage msg;
	m_joinName = game->getName();
	m_joinHost = game->getHostIP();
	m_joinRate = game->getSimulationRate();
	msg.messageType = LANMessage::joinRequest(m_joinRate);
	fillInLANMessage( &msg );
	msg.setSimulationRate(m_joinRate);
	// GeneralsX @feature Captain97r 12/12/2026 Let a 60 Hz host know we can also play at 30 Hz.
	msg.GameToJoin.fallbackProfile = LANMessage::native60Profile;
	msg.GameToJoin.roomSeed = game->getSeed();
	msg.GameToJoin.gameIP = game->getSlot(0)->getIP();
	msg.GameToJoin.exeCRC = TheGlobalData->m_exeCRC;
	msg.GameToJoin.iniCRC = TheGlobalData->m_iniCRC;

	AsciiString s;
	GetStringFromRegistry("\\ergc", "", s);
	strlcpy(msg.GameToJoin.serial, s.str(), ARRAY_SIZE(msg.GameToJoin.serial));
	// GeneralsX @build GitHubCopilot 12/04/2026 Trace REQUEST_JOIN targets and pending-action transitions for LAN/direct-connect joins.
	/* 	fprintf(stderr, "[LAN86] RequestGameJoin local=%d.%d.%d.%d hostIP=%d.%d.%d.%d sendIP=%d.%d.%d.%d prevPending=%d game=%ls direct=%d\n",
		PRINTF_IP_AS_4_INTS(m_localIP), PRINTF_IP_AS_4_INTS(game->getSlot(0)->getIP()), PRINTF_IP_AS_4_INTS(ip),
		m_pendingAction, game->getName().str(), game->getIsDirectConnect()); */

	// GeneralsX @feature sam27697 20/12/2026 A join from the lobby list goes straight to the host as well as by
	// broadcast, so a game that was discovered through a tunnel without broadcast can also be joined (issue #432).
	// The host already gets a direct and a broadcast copy on Direct Connect joins and answers the first one.
	if (ip == 0)
	{
		ip = game->getSlot(0)->getIP();
	}

	sendMessage(&msg, ip);

	m_pendingAction = ACT_JOIN;
	m_expiration = timeGetTime() + m_actionTimeout;
}

void LANAPI::RequestGameJoinDirectConnect(UnsignedInt ipaddress)
{
	if (m_pendingAction != ACT_NONE)
	{
		OnGameJoin( RET_BUSY, nullptr );
		return;
	}

	if (ipaddress == 0)
	{
		OnGameJoin( RET_GAME_GONE, nullptr );
		return;
	}

	m_directConnectRemoteIP = ipaddress;
	// GeneralsX @build GitHubCopilot 12/04/2026 Trace direct-connect discovery requests and pending-action transitions.
	/* 	fprintf(stderr, "[LAN86] RequestGameJoinDirectConnect local=%d.%d.%d.%d remote=%d.%d.%d.%d prevPending=%d\n",
		PRINTF_IP_AS_4_INTS(m_localIP), PRINTF_IP_AS_4_INTS(ipaddress), m_pendingAction); */

	LANMessage msg;
	msg.messageType = LANMessage::MSG_REQUEST_GAME_INFO;
	fillInLANMessage(&msg);
	msg.PlayerInfo.ip = GetLocalIP();
	// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
	CopyWcharToWindowsWideChar(msg.PlayerInfo.playerName, m_name.str(), ARRAY_SIZE(msg.PlayerInfo.playerName) - 1);

	sendMessage(&msg, ipaddress);

	m_pendingAction = ACT_JOINDIRECTCONNECT;
	m_expiration = timeGetTime() + m_actionTimeout;
}

void LANAPI::RequestGameLeave()
{
	LANMessage msg;
	msg.messageType = LANMessage::MSG_REQUEST_GAME_LEAVE;
	fillInLANMessage( &msg );
	// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
	CopyWcharToWindowsWideChar(msg.PlayerInfo.playerName, m_name.str(), ARRAY_SIZE(msg.PlayerInfo.playerName) - 1);
	sendMessage(&msg);
	m_transport->update();  // Send immediately, before OnPlayerLeave below resets everything.

	if (AmIHost())
	{
		// Exit out immediately if we're hosting
		OnPlayerLeave(m_name);
		removeGame(m_currentGame);
		delete m_currentGame;
		m_currentGame = nullptr;
		m_inLobby = true;
	}
	else
	{
		m_pendingAction = ACT_LEAVE;
		m_expiration = timeGetTime() + m_actionTimeout;
	}
}

void LANAPI::RequestGameAnnounce()
{
	// In game - are we a game host?
	if (m_currentGame && !(m_currentGame->getIsDirectConnect()))
	{
		if (AmIHost() || (m_currentGame->isGameInProgress() && TheNetwork && TheNetwork->isPacketRouter())) // if we're in game we should reply if we're the packet router
		{
			AsciiString gameOpts = GameInfoToAsciiString(m_currentGame);
			if (gameOpts.isEmpty())
			{
				return;
			}

			LANMessage reply{};
			fillInLANMessage( &reply );
			reply.messageType = LANMessage::MSG_GAME_ANNOUNCE;

			strlcpy(reply.GameInfo.options,gameOpts.str(), ARRAY_SIZE(reply.GameInfo.options));
			// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
			CopyWcharToWindowsWideChar(reply.GameInfo.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameInfo.gameName) - 1);
			reply.GameInfo.inProgress = m_currentGame->isGameInProgress();
			reply.GameInfo.isDirectConnect = m_currentGame->getIsDirectConnect();

			sendMessage(&reply);
		}
	}
}

void LANAPI::RequestAccept()
{
	if (m_inLobby || !m_currentGame)
		return;

	LANMessage msg;
	fillInLANMessage( &msg );
	msg.messageType = LANMessage::MSG_SET_ACCEPT;
	msg.Accept.isAccepted = true;
	// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
	CopyWcharToWindowsWideChar(msg.Accept.gameName, m_currentGame->getName().str(), ARRAY_SIZE(msg.Accept.gameName) - 1);
	sendMessage(&msg);
}

void LANAPI::RequestHasMap()
{
	if (m_inLobby || !m_currentGame)
		return;

	LANMessage msg;
	fillInLANMessage( &msg );
	msg.messageType = LANMessage::MSG_MAP_AVAILABILITY;
	msg.MapStatus.hasMap = m_currentGame->getSlot(m_currentGame->getLocalSlotNum())->hasMap();
	// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
	CopyWcharToWindowsWideChar(msg.MapStatus.gameName, m_currentGame->getName().str(), ARRAY_SIZE(msg.MapStatus.gameName) - 1);
	CRC mapNameCRC;
//mapNameCRC.computeCRC(m_currentGame->getMap().str(), m_currentGame->getMap().getLength());
	AsciiString portableMapName = TheGameState->realMapPathToPortableMapPath(m_currentGame->getMap());
	mapNameCRC.computeCRC(portableMapName.str(), portableMapName.getLength());
	msg.MapStatus.mapCRC = mapNameCRC.get();
	sendMessage(&msg);

	if (!msg.MapStatus.hasMap)
	{
		UnicodeString text;
		UnicodeString mapDisplayName;
		const MapMetaData *mapData = TheMapCache->findMap( m_currentGame->getMap() );
		Bool willTransfer = TRUE;
		if (mapData)
		{
			mapDisplayName.format(L"%ls", mapData->m_displayName.str());
			if (mapData->m_isOfficial)
				willTransfer = FALSE;
		}
		else
		{
			mapDisplayName.format(L"%hs", TheGameState->getMapLeafName(m_currentGame->getMap()).str());
			willTransfer = WouldMapTransfer(m_currentGame->getMap());
		}
		if (willTransfer)
			text.format(TheGameText->fetch("GUI:LocalPlayerNoMapWillTransfer"), mapDisplayName.str());
		else
			text.format(TheGameText->fetch("GUI:LocalPlayerNoMap"), mapDisplayName.str());
		OnChat(L"SYSTEM", m_localIP, text, LANCHAT_SYSTEM);
	}
}

void LANAPI::RequestChat( UnicodeString message, ChatType format )
{
	LANMessage msg;
	fillInLANMessage( &msg );
	// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
	CopyWcharToWindowsWideChar(msg.Chat.gameName, (m_currentGame) ? m_currentGame->getName().str() : L"", ARRAY_SIZE(msg.Chat.gameName) - 1);
	msg.messageType = LANMessage::MSG_CHAT;
	msg.Chat.chatType = format;
	// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
	CopyWcharToWindowsWideChar(msg.Chat.message, message.str(), ARRAY_SIZE(msg.Chat.message) - 1);
	sendMessage(&msg);

	OnChat(m_name, m_localIP, message, format);
}

void LANAPI::RequestGameStart()
{
	if (m_inLobby || !AmIHost())
		return;

	LANMessage msg;
	msg.messageType = LANMessage::MSG_GAME_START;
	msg.StartTimer.seconds = 0;
	msg.StartTimer.fallbackProfile = LANMessage::native60Profile;
	msg.StartTimer.roomSeed = m_currentGame->getSeed();
	fillInLANMessage( &msg );
	sendMessage(&msg);
	m_transport->update(); // force a send

	OnGameStart();
}

void LANAPI::ResetGameStartTimer()
{
	m_gameStartTime = 0;
	m_gameStartSeconds = 0;
}

void LANAPI::RequestGameStartTimer( Int seconds )
{
	if (m_inLobby || !AmIHost())
		return;

	UnsignedInt now = timeGetTime();
	m_gameStartTime = now + 1000;
	m_gameStartSeconds = (seconds) ? seconds - 1 : 0;

	LANMessage msg;
	msg.messageType = LANMessage::MSG_GAME_START_TIMER;
	msg.StartTimer.seconds = seconds;
	msg.StartTimer.fallbackProfile = LANMessage::native60Profile;
	msg.StartTimer.roomSeed = m_currentGame->getSeed();
	fillInLANMessage( &msg );
	sendMessage(&msg);
	m_transport->update(); // force a send

	OnGameStartTimer(seconds);
}

void LANAPI::RequestGameOptions( AsciiString gameOptions, Bool isPublic, UnsignedInt ip /* = 0 */ )
{
	DEBUG_ASSERTCRASH(gameOptions.getLength() <= m_lanMaxOptionsLength, ("Game options string is too long!"));

	if (!m_currentGame || gameOptions.isEmpty())
	{
		return;
	}

	LANMessage msg;
	fillInLANMessage( &msg );
	msg.messageType = LANMessage::MSG_GAME_OPTIONS;
	// GeneralsX @feature Captain97r 12/12/2026 Repeat the stamp on every options refresh in case the first packet is lost.
	msg.GameOptions.fallbackProfile = LANMessage::native60Profile;
	msg.GameOptions.roomSeed = m_currentGame->getSeed();
	strlcpy(msg.GameOptions.options, gameOptions.str(), ARRAY_SIZE(msg.GameOptions.options));
	sendMessage(&msg, ip);

	m_lastGameopt = gameOptions;

	int player;
	for (player = 0; player<MAX_SLOTS; ++player)
	{
		if (m_currentGame->getIP(player) == m_localIP)
		{
			OnGameOptions(m_localIP, player, AsciiString(msg.GameOptions.options));
			break;
		}
	}

	// We can request game options (side, color, etc) while we don't have a slot yet.  Of course, we don't need to
	// call OnGameOptions for those, so it's okay to silently fail.
	//DEBUG_ASSERTCRASH(player != MAX_SLOTS, ("Requested game options, but we're not in slot list!");
}

void LANAPI::RequestGameCreate( UnicodeString gameName, Bool isDirectConnect )
{
	// No games of the same name should exist...  Ignore that for now.
	/// @todo: make sure LAN games with identical names don't crash things like in RA2.

	if ((!m_inLobby || m_currentGame) && !isDirectConnect)
	{
		DEBUG_ASSERTCRASH(m_inLobby && m_currentGame, ("Can't create a game while in one!"));
		OnGameCreate(LANAPIInterface::RET_BUSY);
		return;
	}

	if (m_pendingAction != ACT_NONE)
	{
		OnGameCreate(LANAPIInterface::RET_BUSY);
		return;
	}

	// GeneralsX @bugfix Captain97r 02/01/2027 Use the same host name for chat, duplicate checks and the advertised slots.
	m_name = GetGameOptionsPlayerName(m_name);

	// Create the local game object
	m_inLobby = false;
	LANGameInfo *myGame = NEW LANGameInfo;

	myGame->setSeed(GetTickCount());

//	myGame->setInProgress(false);
	myGame->enterGame();
	// GeneralsX @feature Captain97r 12/12/2026 Snapshot the host preference once, after enterGame resets the CRC interval.
	const Int rate = OptionPreferences().getNativeSimulationRate();
	myGame->setSimulationRate(rate);
	myGame->allowFallback(true);
	myGame->setCRCInterval(networkCRCIntervalForRate(rate), GameInfo::crcIntervalForRate(rate));
	UnicodeString s;
	s.format(L"%8.8X%8.8X", m_localIP, myGame->getSeed());
	if (gameName.isEmpty())
		s.concat(m_name);
	else
		s.concat(gameName);

	s.truncateTo(g_lanGameNameLength);

	DEBUG_LOG(("Setting local game name to '%ls'", s.str()));

	myGame->setName(s);

	LANGameSlot newSlot;
	newSlot.setState(SLOT_PLAYER, m_name);
	newSlot.setIP(m_localIP);
	newSlot.setPort(NETWORK_BASE_PORT_NUMBER); // LAN game, everyone has a unique IP, so it's ok to use the same port.
	newSlot.setLastHeard(0);
	newSlot.setLogin(m_userName);
	newSlot.setHost(m_hostName);

	myGame->setSlot(0,newSlot);
	myGame->setNext(nullptr);
	LANPreferences pref;

	AsciiString mapName = pref.getPreferredMap();

	myGame->setMap(mapName);
	myGame->setIsDirectConnect(isDirectConnect);

	myGame->setLastHeard(timeGetTime());
	m_currentGame = myGame;

/// @todo: Need to initialize the players elsewere.
/*	for (int player = 1; player < MAX_SLOTS; ++player)
	{
		myGame->setPlayerName(player, L"");
		myGame->setIP(player, 0);
		myGame->setAccepted(player, false);
	}*/

	// Add the game to the local game list
	addGame(myGame);

	// Send an announcement
	//RequestSlotList();
/*
	LANMessage msg;
	wcslcpy(msg.name, m_name.str(), ARRAY_SIZE(msg.name));
	wcscpy(msg.GameInfo.gameName, myGame->getName().str());
	for (player=0; player<MAX_SLOTS; ++player)
	{
		wcscpy(msg.GameInfo.name[player], myGame->getPlayerName(player).str());
		msg.GameInfo.ip[player] = myGame->getIP(player);
		msg.GameInfo.playerAccepted[player] = myGame->getAccepted(player);
	}
	msg.messageType = LANMessage::MSG_GAME_ANNOUNCE;
*/
	OnGameCreate(LANAPIInterface::RET_OK);
}


/*static const char slotListID		= 'S';
static const char gameOptionsID	= 'G';
static const char acceptID			= 'A';
static const char wannaStartID	= 'W';

AsciiString LANAPI::createSlotString()
{
	AsciiString slotList;
	slotList.concat(slotListID);
	for (int i=0; i<MAX_SLOTS; ++i)
	{
		LANGameSlot *slot = GetMyGame()->getLANSlot(i);
		AsciiString str;
		if (slot->isHuman())
		{
			str = "H";
			LANPlayer *user = slot->getUser();
			DEBUG_ASSERTCRASH(user, ("Human player has no User*!"));
			AsciiString name;
			name.translate(user->getName());
			str.concat(name);
			str.concat(',');
		}
		else if (slot->isAI())
		{
			if (slot->getState() == SLOT_EASY_AI)
				str = "CE,";
			if (slot->getState() == SLOT_MED_AI)
				str = "CM,";
			else
				str = "CB,";
		}
		else if (slot->getState() == SLOT_OPEN)
		{
			str = "O,";
		}
		else if (slot->getState() == SLOT_CLOSED)
		{
			str = "X,";
		}
		else
		{
			DEBUG_CRASH(("Bad slot type"));
			str = "X,";
		}

		slotList.concat(str);
	}
	return slotList;
}
*/
/*
void LANAPI::RequestSlotList()
{

	LANMessage reply;
	reply.messageType = LANMessage::MSG_GAME_ANNOUNCE;
	wcslcpy(reply.name, m_name.str(), ARRAY_SIZE(reply.name));
	int player;
	for (player = 0; player < MAX_SLOTS; ++player)
	{
		wcslcpy(reply.GameInfo.name[player], m_currentGame->getPlayerName(player).str(), ARRAY_SIZE(reply.GameInfo.name[player]));
		reply.GameInfo.ip[player] = m_currentGame->getIP(player);
		reply.GameInfo.playerAccepted[player] = m_currentGame->getSlot(player)->isAccepted();
	}
	wcslcpy(reply.GameInfo.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameInfo.gameName));
	reply.GameInfo.inProgress = m_currentGame->isGameInProgress();

	sendMessage(&reply);

	OnSlotList(LANAPIInterface::RET_OK, m_currentGame);
}
*/
void LANAPI::RequestSetName( UnicodeString newName )
{
	newName.trim();
	if (m_pendingAction != ACT_NONE)
	{
		// Can't change name while joining games
		OnNameChange(m_localIP, newName);
		return;
	}

	// Set up timer
	m_lastResendTime = timeGetTime();

	if (m_inLobby && m_pendingAction == ACT_NONE)
	{
		m_name = newName;
		LANMessage msg;
		fillInLANMessage( &msg );
		msg.messageType = LANMessage::MSG_LOBBY_ANNOUNCE;
		sendMessage(&msg);

		// Update the interface
		LANPlayer *player = LookupPlayer(m_localIP);
		if (!player)
		{
			player = NEW LANPlayer;
			player->setIP(m_localIP);
		}
		else
		{
			removePlayer(player);
		}
		player->setName(m_name);
		player->setHost(m_hostName);
		player->setLogin(m_userName);
		player->setLastHeard(timeGetTime());

		addPlayer(player);

		OnNameChange(player->getIP(), player->getName());
	}
}

void LANAPI::fillInLANMessage( LANMessage *msg )
{
	if (!msg)
		return;

	// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
	CopyWcharToWindowsWideChar(msg->name, m_name.str(), ARRAY_SIZE(msg->name) - 1);
	strlcpy(msg->userName, m_userName.str(), ARRAY_SIZE(msg->userName));
	strlcpy(msg->hostName, m_hostName.str(), ARRAY_SIZE(msg->hostName));
	// GeneralsX @feature Captain97r 12/12/2026 Discovery outside a room uses the original message length.
	msg->setSimulationRate(m_currentGame ? m_currentGame->getSimulationRate() : BaseFps);
}

void LANAPI::RequestLobbyLeave( Bool forced )
{
	LANMessage msg;
	msg.messageType = LANMessage::MSG_REQUEST_LOBBY_LEAVE;
	fillInLANMessage( &msg );
	sendMessage(&msg);

	if (forced)
		m_transport->update();
}

// Misc utility functions
LANGameInfo * LANAPI::LookupGame( UnicodeString gameName )
{
	LANGameInfo *theGame = m_games;

	while (theGame && theGame->getName() != gameName)
	{
		theGame = theGame->getNext();
	}

	return theGame; // null means we didn't find anything.
}

LANGameInfo * LANAPI::LookupGameByListOffset( Int offset )
{
	LANGameInfo *theGame = m_games;

	if (offset < 0)
		return nullptr;

	while (offset-- && theGame)
	{
		theGame = theGame->getNext();
	}

	return theGame; // null means we didn't find anything.
}

LANGameInfo* LANAPI::LookupGameByHost(UnsignedInt hostIP)
{
	LANGameInfo* lastGame = nullptr;
	UnsignedInt lastHeard = 0;

	for (LANGameInfo* game = m_games; game; game = game->getNext())
	{
		if (game->getHostIP() == hostIP && game->getLastHeard() >= lastHeard)
		{
			lastGame = game;
			lastHeard = game->getLastHeard();
		}
	}

	return lastGame;
}

void LANAPI::removeGame( LANGameInfo *game )
{
	LANGameInfo *g = m_games;
	if (!game)
	{
		return;
	}
	else if (m_games == game)
	{
		m_games = m_games->getNext();
	}
	else
	{
		while (g->getNext() && g->getNext() != game)
		{
			g = g->getNext();
		}
		if (g->getNext() == game)
		{
			g->setNext(game->getNext());
		}
		else
		{
			// Odd.  We went the whole way without finding it in the list.
			DEBUG_CRASH(("LANGameInfo wasn't in the list"));
		}
	}
}

LANPlayer * LANAPI::LookupPlayer( UnsignedInt playerIP )
{
	LANPlayer *thePlayer = m_lobbyPlayers;

	while (thePlayer && thePlayer->getIP() != playerIP)
	{
		thePlayer = thePlayer->getNext();
	}

	return thePlayer; // null means we didn't find anything.
}

void LANAPI::removePlayer( LANPlayer *player )
{
	LANPlayer *p = m_lobbyPlayers;
	if (!player)
	{
		return;
	}
	else if (m_lobbyPlayers == player)
	{
		m_lobbyPlayers = m_lobbyPlayers->getNext();
	}
	else
	{
		while (p->getNext() && p->getNext() != player)
		{
			p = p->getNext();
		}
		if (p->getNext() == player)
		{
			p->setNext(player->getNext());
		}
		else
		{
			// Odd.  We went the whole way without finding it in the list.
			DEBUG_CRASH(("LANPlayer wasn't in the list"));
		}
	}
}

void LANAPI::addGame( LANGameInfo *game )
{
	if (!m_games)
	{
		m_games = game;
		game->setNext(nullptr);
		return;
	}
	else
	{
		if (game->getName().compareNoCase(m_games->getName()) < 0)
		{
			game->setNext(m_games);
			m_games = game;
			return;
		}
		else
		{
			LANGameInfo *g = m_games;
			while (g->getNext() && g->getNext()->getName().compareNoCase(game->getName()) > 0)
			{
				g = g->getNext();
			}
			game->setNext(g->getNext());
			g->setNext(game);
			return;
		}
	}
}

void LANAPI::addPlayer( LANPlayer *player )
{
	if (!m_lobbyPlayers)
	{
		m_lobbyPlayers = player;
		player->setNext(nullptr);
		return;
	}
	else
	{
		if (player->getName().compareNoCase(m_lobbyPlayers->getName()) < 0)
		{
			player->setNext(m_lobbyPlayers);
			m_lobbyPlayers = player;
			return;
		}
		else
		{
			LANPlayer *p = m_lobbyPlayers;
			while (p->getNext() && p->getNext()->getName().compareNoCase(player->getName()) > 0)
			{
				p = p->getNext();
			}
			player->setNext(p->getNext());
			p->setNext(player);
			return;
		}
	}
}

Bool LANAPI::SetLocalIP( UnsignedInt localIP )
{
	Bool retval = TRUE;
	m_localIP = localIP;
	// GeneralsX @build GitHubCopilot 11/04/2026 Trace LAN socket rebind lifecycle for issue #86 diagnostics.
	/* 	fprintf(stderr, "[LAN86] SetLocalIP rebind from %d.%d.%d.%d to %d.%d.%d.%d:%d\n",
		PRINTF_IP_AS_4_INTS(oldIP), PRINTF_IP_AS_4_INTS(m_localIP), lobbyPort);
	fflush(stderr); */

	m_transport->reset();
#ifdef _WIN32
	retval = m_transport->init(m_localIP, lobbyPort);
#else
	// GeneralsX @feature Mr. Meesseeks 11/07/2026 Bind to INADDR_ANY on POSIX to reliably receive broadcasts across interfaces.
	retval = m_transport->init(INADDR_ANY, lobbyPort);
#endif
	m_transport->allowBroadcasts(true);
	/* 	fprintf(stderr, "[LAN86] SetLocalIP result init=%d allowBroadcasts=%d local=%d.%d.%d.%d:%d\n",
		retval, broadcastsEnabled, PRINTF_IP_AS_4_INTS(m_localIP), lobbyPort);
	fflush(stderr); */

	return retval;
}

void LANAPI::SetLocalIP( AsciiString localIP )
{
	UnsignedInt resolvedIP = ResolveIP(localIP);
	SetLocalIP(resolvedIP);
}

// GeneralsX @bugfix Mr. Meesseeks 29/09/2026 Recognize local host if slot 0 IP matches either m_localIP or any local interface.
Bool LANAPI::AmIHost()
{
	return m_currentGame && (m_currentGame->getIP(0) == m_localIP || LANInterfaceDevice::isLocalHostAddress(m_currentGame->getIP(0)));
}

void LANAPI::setIsActive(Bool isActive) {
	DEBUG_LOG(("LANAPI::setIsActive - entering"));
	if (isActive != m_isActive) {
		DEBUG_LOG(("LANAPI::setIsActive - m_isActive changed to %s", isActive ? "TRUE" : "FALSE"));
		if (isActive == FALSE) {
			if ((m_inLobby == FALSE) && (m_currentGame != nullptr)) {
				LANMessage msg;
				fillInLANMessage( &msg );
				msg.messageType = LANMessage::MSG_INACTIVE;
				sendMessage(&msg);
				DEBUG_LOG(("LANAPI::setIsActive - sent an IsActive message"));
			}
		}
	}
	m_isActive = isActive;
}
