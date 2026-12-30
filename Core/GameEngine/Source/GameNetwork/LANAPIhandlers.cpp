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

///////////////////////////////////////////////////////////////////////////////////////
// FILE: LANAPIHandlers.cpp
// Author: Matthew D. Campbell, October 2001
// Description: LAN callback handlers
///////////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/crc.h"
#include "Common/GameState.h"
#include "Common/Registry.h"
#include "Common/GlobalData.h"
#include "Common/QuotedPrintable.h"
#include "Common/UserPreferences.h"
#include "GameNetwork/LANAPI.h"
#include "GameNetwork/LANAPICallbacks.h"
#include "GameNetwork/LANInterfaceDevice.h"
#include "GameClient/MapUtil.h"

// GeneralsX @build BenderAI 13/02/2026 WideCharWindows conversion helpers (fighter19 pattern)
// These functions handle conversion between WideChar (wchar_t) and WideCharWindows (uint16_t)
// Required because wchar_t size varies (2 bytes Windows, 4 bytes Linux) but network protocol needs fixed size

void CopyWcharToWindowsWideChar( WideCharWindows *dest, const WideChar *src, UnsignedInt len )
{
	for (UnsignedInt i = 0; i < len; ++i)
	{
		dest[i] = src[i];
	}
	dest[len] = 0;
}

wchar_t *GetWindowsWideCharAsWchar( WideCharWindows *src )
{
	static wchar_t buf[MAX_COMPUTERNAME_LENGTH];
	// Get the length of the string
	UnsignedInt len = 0;
	while (src[len] != 0)
	{
		++len;
	}

	if (len > MAX_COMPUTERNAME_LENGTH)
	{
		return NULL; // too long
	}

	// Copy the string
	for (UnsignedInt i = 0; i < len; ++i)
	{
		buf[i] = src[i];
	}
	buf[len] = 0;
	return buf;
}

void LANAPI::handleRequestLocations( LANMessage *msg, UnsignedInt senderIP, Int requesterRate )
{
	/* 	fprintf(stderr, "[LAN86] handleRequestLocations sender=%d.%d.%d.%d inLobby=%d currentGame=%d\n",
		PRINTF_IP_AS_4_INTS(senderIP), m_inLobby, (m_currentGame != nullptr)); */
	if (m_inLobby)
	{
		LANMessage reply{};
		fillInLANMessage( &reply );
		reply.messageType = LANMessage::MSG_LOBBY_ANNOUNCE;

		// GeneralsX @feature sam27697 20/12/2026 Answer the requester directly as well as by broadcast, so a player
		// who reaches us through a tunnel without broadcast (WireGuard, Tailscale) still gets the answer (issue #432).
		sendMessage(&reply, senderIP);
		m_lastResendTime = timeGetTime();

		// GeneralsX @bugfix sam27697 21/12/2026 This answer replaces the next periodic announcement, which is also what
		// keeps our own lobby entry fresh. Refresh it here, or a peer that asks every few seconds (discovery peers do)
		// makes our own name drop out of our player list (issue #432).
		LANPlayer *localPlayer = LookupPlayer(m_localIP);
		if (localPlayer != nullptr)
		{
			localPlayer->setLastHeard(m_lastResendTime);
		}
	}
	else
	{
		// In game - are we a game host?
		if (m_currentGame && AmIHost())
		{
			AsciiString gameOpts = GenerateGameOptionsString();
			if (!gameOpts.isEmpty())
			{
				LANMessage reply{};
				fillInLANMessage( &reply );
				reply.messageType = LANMessage::MSG_GAME_ANNOUNCE;
				strlcpy(reply.GameInfo.options, gameOpts.str(), ARRAY_SIZE(reply.GameInfo.options));
				// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
				CopyWcharToWindowsWideChar(reply.GameInfo.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameInfo.gameName) - 1);
				reply.GameInfo.inProgress = m_currentGame->isGameInProgress();
				reply.GameInfo.isDirectConnect = m_currentGame->getIsDirectConnect();

				// GeneralsX @feature sam27697 20/12/2026 Answer the requester directly as well as by broadcast (issue #432).
				// GeneralsX @bugfix Captain97r 12/12/2026 Give a fixed 60 Hz browser its original full-length advertisement.
				sendMessage(&reply, senderIP, requesterRate == 60);
			}
		}
		else
		{
			// We're a joiner
		}
	}
	// Add the player to the lobby player list
	LANPlayer *player = LookupPlayer(senderIP);
	if (!player)
	{
		player = NEW LANPlayer;
		player->setIP(senderIP);
	}
	else
	{
		removePlayer(player);
	}
	// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
	player->setName(UnicodeString(GetWindowsWideCharAsWchar(msg->name)));
	player->setHost(msg->hostName);
	player->setLogin(msg->userName);
	player->setLastHeard(timeGetTime());

	addPlayer(player);
	/* 	fprintf(stderr, "[LAN86] handleRequestLocations player=%d.%d.%d.%d name=%ls host=%s login=%s\n",
		PRINTF_IP_AS_4_INTS(player->getIP()), player->getName().str(), player->getHost().str(), player->getLogin().str()); */

	OnNameChange(player->getIP(), player->getName());
}

void LANAPI::handleGameAnnounce( LANMessage *msg, UnsignedInt senderIP, Int simulationRate )
{
	/* 	fprintf(stderr, "[LAN86] handleGameAnnounce sender=%d.%d.%d.%d game=%ls inProgress=%d direct=%d\n",
		PRINTF_IP_AS_4_INTS(senderIP), GetWindowsWideCharAsWchar(msg->GameInfo.gameName),
		msg->GameInfo.inProgress, msg->GameInfo.isDirectConnect); */
	// GeneralsX @bugfix Mr. Meesseeks 29/09/2026 Ignore self-announcements from any active local interface on multi-homed hosts.
	if (senderIP == m_localIP || (AmIHost() && LANInterfaceDevice::isLocalHostAddress(senderIP)))
	{
		return; // Don't try to update own info
	}
	else if (m_currentGame && m_currentGame->isGameInProgress())
	{
		return; // Don't care about games if we're playing
	}
	// GeneralsX @bugfix Captain97r 12/12/2026 A delayed Direct Connect response must not start another join.
	else if (senderIP == m_directConnectRemoteIP && m_pendingAction == ACT_JOINDIRECTCONNECT)
	{

		if (m_currentGame == nullptr)
		{
			// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
			LANGameInfo *game = LookupGame(UnicodeString(GetWindowsWideCharAsWchar(msg->GameInfo.gameName)));
			if (!game)
			{
				game = NEW LANGameInfo;
				// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
				game->setName(UnicodeString(GetWindowsWideCharAsWchar(msg->GameInfo.gameName)));
				addGame(game);
			}
			game->setSimulationRate(simulationRate);
			Bool success = ParseGameOptionsString(game,AsciiString(msg->GameInfo.options));
			game->setGameInProgress(msg->GameInfo.inProgress);
			game->setIsDirectConnect(msg->GameInfo.isDirectConnect);
			game->setLastHeard(timeGetTime());
			if (!success)
			{
				// remove from list
				removeGame(game);
				delete game;
				return;
			}
			RequestGameJoin(game, m_directConnectRemoteIP);
		}
	}
	else
	{
		// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
		LANGameInfo *game = LookupGame(UnicodeString(GetWindowsWideCharAsWchar(msg->GameInfo.gameName)));
		if (!game)
		{
			game = NEW LANGameInfo;
			// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
			game->setName(UnicodeString(GetWindowsWideCharAsWchar(msg->GameInfo.gameName)));
			addGame(game);
		}
		// GeneralsX @feature Captain97r 12/12/2026 Discovery cannot change a joined room or its agreed clock.
		if (game == m_currentGame)
			return;
		// GeneralsX @bugfix Captain97r 28/12/2026 Refresh the pending host's timestamp without changing the requested settings.
		if (m_pendingAction == ACT_JOIN && game->getName() == m_joinName)
		{
			if (senderIP == m_joinHost)
				game->setLastHeard(timeGetTime());
			return;
		}
		game->setSimulationRate(simulationRate);
		Bool success = ParseGameOptionsString(game,AsciiString(msg->GameInfo.options));
		game->setGameInProgress(msg->GameInfo.inProgress);
		game->setIsDirectConnect(msg->GameInfo.isDirectConnect);
		game->setLastHeard(timeGetTime());
		if (!success)
		{
			// remove from list
			removeGame(game);
			delete game;
			game = nullptr;
			/* 			fprintf(stderr, "[LAN86] handleGameAnnounce parse failed sender=%d.%d.%d.%d\n",
				PRINTF_IP_AS_4_INTS(senderIP)); */
		}
		else if (game != nullptr)
		{
			/* 			fprintf(stderr, "[LAN86] handleGameAnnounce accepted game host=%d.%d.%d.%d name=%ls\n",
				PRINTF_IP_AS_4_INTS(senderIP), game->getName().str()); */
		}

		OnGameList( m_games );
	//	if (game == m_currentGame && !m_inLobby)
	//		OnSlotList(RET_OK, game);
	}
}

void LANAPI::handleLobbyAnnounce( LANMessage *msg, UnsignedInt senderIP )
{
	/* 	fprintf(stderr, "[LAN86] handleLobbyAnnounce sender=%d.%d.%d.%d name=%ls host=%s login=%s\n",
		PRINTF_IP_AS_4_INTS(senderIP), GetWindowsWideCharAsWchar(msg->name), msg->hostName, msg->userName); */
	LANPlayer *player = LookupPlayer(senderIP);
	if (!player)
	{
		player = NEW LANPlayer;
		player->setIP(senderIP);
	}
	else
	{
		removePlayer(player);
	}
	// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
	player->setName(UnicodeString(GetWindowsWideCharAsWchar(msg->name)));
	player->setHost(msg->hostName);
	player->setLogin(msg->userName);
	player->setLastHeard(timeGetTime());

	addPlayer(player);
	/* 	fprintf(stderr, "[LAN86] handleLobbyAnnounce updated player=%d.%d.%d.%d name=%ls\n",
		PRINTF_IP_AS_4_INTS(player->getIP()), player->getName().str()); */

	OnNameChange(player->getIP(), player->getName());
}

void LANAPI::handleRequestGameInfo( LANMessage *msg, UnsignedInt senderIP, Int requesterRate )
{
	/* 	fprintf(stderr, "[LAN86] handleRequestGameInfo sender=%d.%d.%d.%d requesterIP=%d.%d.%d.%d requesterName=%ls\n",
		PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(msg->PlayerInfo.ip), GetWindowsWideCharAsWchar(msg->PlayerInfo.playerName)); */
	// In game - are we a game host?
	if (m_currentGame)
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

			// GeneralsX @feature Captain97r 12/12/2026 An older fixed 60 Hz Direct Connect caller needs the full profile.
			sendMessage(&reply, senderIP, requesterRate == 60, m_localIP);
		}
	}
}

static Bool IsInvalidCharForPlayerName(const WideChar c)
{
	return c < L' ' || // C0 control chars
		c == L',' || c == L':' || c == L';' || // chars used for strtok in ParseAsciiStringToGameInfo
		(c >= L'\x007f' && c <= L'\x009f') || // DEL + C1 control chars
		c == L'\x2028' || c == L'\x2029' || // line and paragraph separators
		(c >= L'\xdc00' && c <= L'\xdfff') || // low surrogate, for chars beyond the Unicode Basic Multilingual Plane
		(c >= L'\xd800' && c <= L'\xdbff'); // high surrogate, for chars beyond the BMP
}

static Bool IsSpaceCharacter(const WideChar c)
{
	return c == L' ' || // space
		c == L'\xA0' || // no-break space
		c == L'\x1680' || // ogham space mark
		(c >= L'\x2000' && c <= L'\x200A') || // en/em spaces, figure, punctuation, thin, hair
		c == L'\x202F' || // narrow no-break space
		c == L'\x205F' || // medium mathematical space
		c == L'\x3000'; // ideographic space
}

static Bool ContainsInvalidChars(const WideChar* playerName)
{
	DEBUG_ASSERTCRASH(playerName != nullptr, ("playerName is null"));
	while (*playerName)
	{
		if (IsInvalidCharForPlayerName(*playerName++))
			return true;
	}

	return false;
}

static Bool ContainsAnyReadableChars(const WideChar* playerName)
{
	DEBUG_ASSERTCRASH(playerName != nullptr, ("playerName is null"));
	while (*playerName)
	{
		if (!IsSpaceCharacter(*playerName++))
			return true;
	}

	return false;
}

void LANAPI::handleRequestJoin( LANMessage *msg, UnsignedInt senderIP, Int simulationRate )
{
	UnsignedInt responseIP = senderIP;	// need this cause the player may or may not be
																			// in the player list at the sendMessage.
	// GeneralsX @bugfix GitHubCopilot 12/04/2026 Keep join responses unicast so the joining client does not depend on LAN broadcast delivery.
	/* 	fprintf(stderr, "[LAN86] handleRequestJoin sender=%d.%d.%d.%d targetGameIP=%d.%d.%d.%d localIP=%d.%d.%d.%d pending=%d inLobby=%d\n",
		PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(msg->GameToJoin.gameIP), PRINTF_IP_AS_4_INTS(m_localIP),
		m_pendingAction, m_inLobby); */

	// GeneralsX @bugfix Mr. Meesseeks 29/09/2026 Accept join requests targeted at either m_localIP or any local interface IP.
	if (msg->GameToJoin.gameIP != m_localIP && !LANInterfaceDevice::isLocalHostAddress(msg->GameToJoin.gameIP))
	{
		/* 		fprintf(stderr, "[LAN86] handleRequestJoin ignored sender=%d.%d.%d.%d reason=wrong-game-ip\n",
			PRINTF_IP_AS_4_INTS(senderIP)); */
		return; // Not us.  Ignore it.
	}

	// GeneralsX @bugfix Mr. Meesseeks 29/09/2026 Use target game IP for join replies without mutating m_localIP on the host.
	// Keeping m_localIP consistent with slot 0 ensures host-role checks and game announcements remain intact.
	UnsignedInt replyGameIP = msg->GameToJoin.gameIP;

	LANMessage reply{};
	fillInLANMessage( &reply );
	if (!m_inLobby && m_currentGame && AmIHost())
	{
		// GeneralsX @bugfix Captain97r 27/12/2026 A delayed 60 Hz request may recover an existing slot after fallback.
		const Bool stamped = msg->GameToJoin.fallbackProfile == LANMessage::native60Profile;
		const Int roomRate = m_currentGame->getSimulationRate();
		const Bool canJoinAtRate = simulationRate == roomRate || (simulationRate == BaseFps && m_currentGame->canFallBack());
		const Bool retryOnly = stamped && simulationRate == 60 && roomRate == BaseFps;
		if (m_currentGame->isGameInProgress())
		{
			reply.messageType = LANMessage::MSG_JOIN_DENY;
			reply.GameNotJoined.reason = LANAPIInterface::RET_GAME_STARTED;
			reply.GameNotJoined.gameIP = replyGameIP;
			reply.GameNotJoined.playerIP = senderIP;
			/* 			fprintf(stderr, "[LAN86] handleRequestJoin deny sender=%d.%d.%d.%d reason=game-started responseIP=%d.%d.%d.%d\n",
				PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(responseIP)); */
			DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because game already started."));
		}
		// GeneralsX @feature Captain97r 26/11/2026 Reject mismatched simulation profiles before assigning a lobby slot.
		else if (!simulationRate ||
			(stamped && msg->GameToJoin.roomSeed != m_currentGame->getSeed()) ||
			(!canJoinAtRate && !retryOnly) ||
			msg->messageType != LANMessage::joinRequest(simulationRate))
		{
			reply.messageType = LANMessage::MSG_JOIN_DENY;
			// Original clients understand the existing game-version mismatch reason.
			reply.GameNotJoined.reason = msg->messageType == LANMessage::MSG_REQUEST_JOIN
				? LANAPIInterface::RET_CRC_MISMATCH : LANAPIInterface::RET_SIMULATION_MISMATCH;
			CopyWcharToWindowsWideChar(reply.GameNotJoined.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameNotJoined.gameName) - 1);
			reply.GameNotJoined.gameIP = replyGameIP;
			reply.GameNotJoined.playerIP = senderIP;
		}
		else
		{
			int player;
			Bool canJoin = true;

			// see if the CRCs match
#if defined(RTS_DEBUG)
			if (TheGlobalData->m_netMinPlayers > 0) {
#endif
// TheSuperHackers @todo Enable CRC checks!
#if !RTS_ZEROHOUR
			// GeneralsX @bugfix bulle21 30/12/2026 Do not compare exeCRC: it hashes the executable file, so it always differs
			// between platforms and blocked every cross-platform LAN game. iniCRC still rejects different game data.
			if (msg->GameToJoin.iniCRC != TheGlobalData->m_iniCRC)
			{
				DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because of CRC mismatch. CRCs are them/us INI:%X/%X exe:%X/%X",
					msg->GameToJoin.iniCRC, TheGlobalData->m_iniCRC,
					msg->GameToJoin.exeCRC, TheGlobalData->m_exeCRC));
				reply.messageType = LANMessage::MSG_JOIN_DENY;
				reply.GameNotJoined.reason = LANAPIInterface::RET_CRC_MISMATCH;
				reply.GameNotJoined.gameIP = replyGameIP;
				reply.GameNotJoined.playerIP = senderIP;
				canJoin = false;
			}
#endif
#if defined(RTS_DEBUG)
			}
#endif

// TheSuperHackers @tweak Disables the duplicate serial check
#if 0
			// check for a duplicate serial
			AsciiString s;
			for (player = 0; canJoin && player<MAX_SLOTS; ++player)
			{
				LANGameSlot *slot = m_currentGame->getLANSlot(player);
				s.clear();
				if (player == 0)
				{
					GetStringFromRegistry("\\ergc", "", s);
				}
				else if (slot->isHuman())
				{
					s = slot->getSerial();
					if (s.isEmpty())
						s = "<Munkee>";
				}

				if (s.isNotEmpty())
				{
					DEBUG_LOG(("Checking serial '%s' in slot %d", s.str(), player));

					if (!strncmp(s.str(), msg->GameToJoin.serial, g_maxSerialLength))
					{
						// serials match!  kick the punk!
						reply.messageType = LANMessage::MSG_JOIN_DENY;
						reply.GameNotJoined.reason = LANAPIInterface::RET_SERIAL_DUPE;
						reply.GameNotJoined.gameIP = replyGameIP;
						reply.GameNotJoined.playerIP = senderIP;
						canJoin = false;

						DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because of duplicate serial # (%s).", s.str()));
						break;
					}
				}
			}
#endif

			// TheSuperHackers @bugfix slurmlord 18/09/2025 need to validate the name of the connecting player before
			// allowing them to join to prevent messing up the format of game state string. Commas, colons, semicolons etc.
			// should not be in a player name. It should also not consist of only space characters.
			if (canJoin)
			{
				// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
				if (ContainsInvalidChars(GetWindowsWideCharAsWchar(msg->name)) || !ContainsAnyReadableChars(GetWindowsWideCharAsWchar(msg->name)))
				{
					// Just deny with a duplicate name reason, for backwards compatibility with retail
					reply.messageType = LANMessage::MSG_JOIN_DENY;
					reply.GameNotJoined.reason = LANAPIInterface::RET_DUPLICATE_NAME;
					reply.GameNotJoined.gameIP = replyGameIP;
					reply.GameNotJoined.playerIP = senderIP;
					canJoin = false;
					/* 					fprintf(stderr, "[LAN86] handleRequestJoin deny sender=%d.%d.%d.%d reason=invalid-name responseIP=%d.%d.%d.%d\n",
						PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(responseIP)); */

					DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because of illegal characters in the player name."));
				}
			}	

			// Then see if the player has a duplicate name
			for (player = 0; canJoin && player<MAX_SLOTS; ++player)
			{
				LANGameSlot *slot = m_currentGame->getLANSlot(player);
				// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
				if (slot->isHuman() && slot->getName().compare(GetWindowsWideCharAsWchar(msg->name)) == 0)
				{
					// GeneralsX @bugfix fbraz3 22/12/2026 Treat a repeated join request from an already accepted player
					// (same IP, name, and serial) as idempotent and resend MSG_JOIN_ACCEPT instead of RET_DUPLICATE_NAME.
					if (player > 0 && slot->getIP() == senderIP && slot->getSerial().compare(msg->GameToJoin.serial) == 0)
					{
						reply.messageType = LANMessage::MSG_JOIN_ACCEPT;
						CopyWcharToWindowsWideChar(reply.GameJoined.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameJoined.gameName) - 1);
						reply.GameJoined.slotPosition = player;
						reply.GameJoined.gameIP = replyGameIP;
						reply.GameJoined.playerIP = senderIP;
						// GeneralsX @bugfix Captain97r 27/12/2026 Confirm the new rate only to the same admitted guest.
						if (retryOnly)
						{
							reply.GameJoined.fallbackProfile = LANMessage::native60Profile;
							reply.GameJoined.roomSeed = m_currentGame->getSeed();
						}
						slot->setLastHeard(timeGetTime());
						canJoin = false;
						DEBUG_LOG(("LANAPI::handleRequestJoin - repeated join from accepted player, resending accept."));
						break;
					}
					// just deny duplicates
					reply.messageType = LANMessage::MSG_JOIN_DENY;
					reply.GameNotJoined.reason = LANAPIInterface::RET_DUPLICATE_NAME;
					reply.GameNotJoined.gameIP = replyGameIP;
					reply.GameNotJoined.playerIP = senderIP;
					canJoin = false;
					/* 					fprintf(stderr, "[LAN86] handleRequestJoin deny sender=%d.%d.%d.%d reason=duplicate-name responseIP=%d.%d.%d.%d\n",
						PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(responseIP)); */

					DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because of duplicate names."));
					break;
				}
			}

			// GeneralsX @bugfix Captain97r 27/12/2026 A stale 60 Hz request must never claim a new slot in a 30 Hz room.
			if (canJoin && retryOnly)
			{
				reply.messageType = LANMessage::MSG_JOIN_DENY;
				reply.GameNotJoined.reason = LANAPIInterface::RET_SIMULATION_MISMATCH;
				CopyWcharToWindowsWideChar(reply.GameNotJoined.gameName, m_currentGame->getName().str(),
					ARRAY_SIZE(reply.GameNotJoined.gameName) - 1);
				reply.GameNotJoined.gameIP = replyGameIP;
				reply.GameNotJoined.playerIP = senderIP;
				canJoin = false;
			}

			// TheSuperHackers @bugfix Stubbjax 26/09/2025 Players can now join open slots regardless of starting spots on the map.
			for (player = 0; canJoin && player<MAX_SLOTS; ++player)
			{
				if (m_currentGame->getLANSlot(player)->isOpen())
				{
					// GeneralsX @feature Captain97r 12/12/2026 Commit the downgrade only after validation and finding a free slot.
					// OnPlayerJoin cancels the countdown and resets all previous acceptances.
					if (m_currentGame->canFallBack())
					{
						if (simulationRate == BaseFps)
						{
							m_currentGame->setSimulationRate(BaseFps);
							m_currentGame->setCRCInterval(networkCRCIntervalForRate(BaseFps), GameInfo::retailCRCInterval);
							reply.setSimulationRate(BaseFps);
						}
						else if (msg->GameToJoin.fallbackProfile != LANMessage::native60Profile ||
							msg->GameToJoin.roomSeed != m_currentGame->getSeed())
							m_currentGame->allowFallback(false);
					}

					// OK, add him in.
					reply.messageType = LANMessage::MSG_JOIN_ACCEPT;
					// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
					CopyWcharToWindowsWideChar(reply.GameJoined.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameJoined.gameName) - 1);
					reply.GameJoined.slotPosition = player;
					reply.GameJoined.gameIP = replyGameIP;
					reply.GameJoined.playerIP = senderIP;

					LANGameSlot newSlot;
					// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
					newSlot.setState(SLOT_PLAYER, UnicodeString(GetWindowsWideCharAsWchar(msg->name)));
					newSlot.setIP(senderIP);
					newSlot.setPort(NETWORK_BASE_PORT_NUMBER);
					newSlot.setLastHeard(timeGetTime());
					newSlot.setSerial(msg->GameToJoin.serial);
					m_currentGame->setSlot(player,newSlot);
					DEBUG_LOG(("LANAPI::handleRequestJoin - added player %ls at ip 0x%08x to the game", msg->name, senderIP));
					/* 					fprintf(stderr, "[LAN86] handleRequestJoin accept sender=%d.%d.%d.%d slot=%d responseIP=%d.%d.%d.%d game=%ls\n",
						PRINTF_IP_AS_4_INTS(senderIP), player, PRINTF_IP_AS_4_INTS(responseIP), m_currentGame->getName().str()); */

					// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
					OnPlayerJoin(player, UnicodeString(GetWindowsWideCharAsWchar(msg->name)));

					break;
				}
			}

			if (canJoin && player == MAX_SLOTS)
			{
				reply.messageType = LANMessage::MSG_JOIN_DENY;
				// GeneralsX @bugfix BenderAI 13/02/2026 Use CopyWcharToWindowsWideChar (fighter19 pattern)
				CopyWcharToWindowsWideChar(reply.GameNotJoined.gameName, m_currentGame->getName().str(), ARRAY_SIZE(reply.GameNotJoined.gameName) - 1);
				reply.GameNotJoined.reason = LANAPIInterface::RET_GAME_FULL;
				reply.GameNotJoined.gameIP = m_localIP;
				reply.GameNotJoined.playerIP = senderIP;
				/* 				fprintf(stderr, "[LAN86] handleRequestJoin deny sender=%d.%d.%d.%d reason=game-full responseIP=%d.%d.%d.%d\n",
					PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(responseIP)); */
				DEBUG_LOG(("LANAPI::handleRequestJoin - join denied because game is full."));
			}
		}
	}
	else
	{
		reply.messageType = LANMessage::MSG_JOIN_DENY;
		reply.GameNotJoined.reason = LANAPIInterface::RET_GAME_GONE;
		reply.GameNotJoined.gameIP = m_localIP;
		reply.GameNotJoined.playerIP = senderIP;
		/* 		fprintf(stderr, "[LAN86] handleRequestJoin deny sender=%d.%d.%d.%d reason=game-gone responseIP=%d.%d.%d.%d\n",
			PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(responseIP)); */
	}
	sendMessage(&reply, responseIP);
	RequestGameOptions(GenerateGameOptionsString(), true);
}

// GeneralsX @bugfix Captain97r 27/12/2026 A pending guest missed the original approval and the subsequent room updates.
Bool LANAPI::acceptJoinRate(const LANMessage &reply, LANGameInfo &room, Int rate) const
{
	if (!rate || room.getSimulationRate() != m_joinRate)
		return false;
	if (rate == m_joinRate)
		return true;
	if (m_joinRate != 60 || rate != BaseFps || reply.GameJoined.fallbackProfile != LANMessage::native60Profile ||
		reply.GameJoined.roomSeed != room.getSeed())
		return false;

	room.setSimulationRate(BaseFps);
	room.setCRCInterval(networkCRCIntervalForRate(BaseFps), GameInfo::retailCRCInterval);
	return true;
}

void LANAPI::handleJoinAccept( LANMessage *msg, UnsignedInt senderIP, Int simulationRate )
{
	// GeneralsX @build GitHubCopilot 12/04/2026 Trace directed join-accept processing and pending action transitions for LAN/direct-connect debugging.
	/* 	fprintf(stderr, "[LAN86] handleJoinAccept sender=%d.%d.%d.%d playerIP=%d.%d.%d.%d localIP=%d.%d.%d.%d pending=%d slot=%d game=%ls\n",
		PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(msg->GameJoined.playerIP), PRINTF_IP_AS_4_INTS(m_localIP),
		m_pendingAction, msg->GameJoined.slotPosition, GetWindowsWideCharAsWchar(msg->GameJoined.gameName)); */
	// GeneralsX @bugfix Mr. Meesseeks 29/09/2026 Accept join response if playerIP matches m_localIP or any local interface IP.
	if (msg->GameJoined.playerIP == m_localIP || LANInterfaceDevice::isLocalHostAddress(msg->GameJoined.playerIP)) // Is it for us?
	{
		if (m_pendingAction == ACT_JOIN) // Are we trying to join?
		{
			// GeneralsX @feature Captain97r 12/12/2026 Allow a reply interface alias but require the requested host and room.
			if (msg->GameJoined.gameIP != m_joinHost || m_joinName.compare(GetWindowsWideCharAsWchar(msg->GameJoined.gameName)) ||
				msg->GameJoined.slotPosition <= 0 || msg->GameJoined.slotPosition >= MAX_SLOTS)
				return;
			LANGameInfo *room = LookupGame(m_joinName);
			if (!room || room->getHostIP() != m_joinHost || !acceptJoinRate(*msg, *room, simulationRate))
			{
				m_pendingAction = ACT_NONE;
				m_expiration = 0;
				m_directConnectRemoteIP = 0;
				OnGameJoin(RET_SIMULATION_MISMATCH, nullptr);
				return;
			}

			// If host responded using a different local interface IP (e.g. Ethernet while m_localIP was Wi-Fi),
			// align our active local IP with the real interface the host accepted us on.
			// Note: We assign m_localIP directly instead of calling SetLocalIP() to avoid resetting
			// transport buffers while LANAPI::update() is processing incoming packets.
			if (m_localIP != msg->GameJoined.playerIP && LANInterfaceDevice::isRealLocalInterfaceAddress(msg->GameJoined.playerIP))
			{
				m_localIP = msg->GameJoined.playerIP;
			}

			m_currentGame = room;
			// GeneralsX @bugfix Captain97r 27/12/2026 The recorder looks up our slot by the room's copy of the accepted IP.
			m_currentGame->setLocalIP(m_localIP);
			m_currentGame->allowFallback(true);
			m_inLobby = false;
			AsciiString options = GameInfoToAsciiString(m_currentGame);
			m_currentGame->enterGame();
			ParseAsciiStringToGameInfo(m_currentGame, options, simulationRate);

			Int pos = msg->GameJoined.slotPosition;
			LANGameSlot slot;
			slot.setState(SLOT_PLAYER, m_name);
			slot.setIP(m_localIP);
			slot.setPort(NETWORK_BASE_PORT_NUMBER);
			slot.setLastHeard(0);
			slot.setLogin(m_userName);
			slot.setHost(m_hostName);
			m_currentGame->setSlot(pos, slot);

			m_currentGame->getLANSlot(0)->setHost(msg->hostName);
			m_currentGame->getLANSlot(0)->setLogin(msg->userName);

			LANPreferences prefs;
			AsciiString entry;
			entry.format("%d.%d.%d.%d:%s", PRINTF_IP_AS_4_INTS(senderIP), UnicodeStringToQuotedPrintable(m_currentGame->getSlot(0)->getName()).str());
			prefs["RemoteIP0"] = entry;
			prefs.write();

			OnGameJoin(RET_OK, m_currentGame);
			m_pendingAction = ACT_NONE;
			m_expiration = 0;
		}
		else
		{
			/* 			fprintf(stderr, "[LAN86] handleJoinAccept ignored sender=%d.%d.%d.%d reason=unexpected-pending-action pending=%d\n",
				PRINTF_IP_AS_4_INTS(senderIP), m_pendingAction); */
		}
	}
}

void LANAPI::handleJoinDeny( LANMessage *msg, UnsignedInt senderIP )
{
	/* 	fprintf(stderr, "[LAN86] handleJoinDeny sender=%d.%d.%d.%d playerIP=%d.%d.%d.%d localIP=%d.%d.%d.%d pending=%d reason=%d game=%ls\n",
		PRINTF_IP_AS_4_INTS(senderIP), PRINTF_IP_AS_4_INTS(msg->GameJoined.playerIP), PRINTF_IP_AS_4_INTS(m_localIP),
		m_pendingAction, msg->GameNotJoined.reason, GetWindowsWideCharAsWchar(msg->GameNotJoined.gameName)); */
	// GeneralsX @bugfix Mr. Meesseeks 29/09/2026 Accept join deny if playerIP matches m_localIP or any local interface IP.
	if (msg->GameNotJoined.playerIP == m_localIP || LANInterfaceDevice::isLocalHostAddress(msg->GameNotJoined.playerIP))
	{
		// GeneralsX @bugfix Captain97r 12/12/2026 Older hosts can omit the name on denial. Ignore a late reply from another host.
		if (m_pendingAction == ACT_JOIN && msg->GameNotJoined.gameIP == m_joinHost)
		{
			OnGameJoin(msg->GameNotJoined.reason, LookupGame(m_joinName));
			m_pendingAction = ACT_NONE;
			m_expiration = 0;
		}
	}
}

void LANAPI::handleRequestGameLeave( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame && !m_currentGame->isGameInProgress())
	{
		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame->getIP(player) == senderIP)
			{
				if (player == 0)
				{
					OnHostLeave();
					removeGame(m_currentGame);
					delete m_currentGame;
					m_currentGame = nullptr;

					/// @todo re-add myself to lobby?  Or just keep me there all the time?  If we send a LOBBY_ANNOUNCE things'll work out...
					LANPlayer *lanPlayer = LookupPlayer(m_localIP);
					if (!lanPlayer)
					{
						lanPlayer = NEW LANPlayer;
						lanPlayer->setIP(m_localIP);
					}
					else
					{
						removePlayer(lanPlayer);
					}
					lanPlayer->setName(UnicodeString(m_name));
					lanPlayer->setHost(m_hostName);
					lanPlayer->setLogin(m_userName);
					lanPlayer->setLastHeard(timeGetTime());
					addPlayer(lanPlayer);

				}
				else
				{
					if (AmIHost())
					{
						// remove the deadbeat
						LANGameSlot slot;
						slot.setState(SLOT_OPEN);
						m_currentGame->setSlot( player, slot );
					}
					// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
					OnPlayerLeave(UnicodeString(GetWindowsWideCharAsWchar(msg->name)));
					m_currentGame->getLANSlot(player)->setState(SLOT_OPEN);
					m_currentGame->resetAccepted();
					RequestGameOptions(GenerateGameOptionsString(), false, senderIP);
					//m_currentGame->endGame();
				}
				break;
			}
			DEBUG_ASSERTCRASH(player < MAX_SLOTS, ("Didn't find player!"));
		}
	}
	else if (m_inLobby)
	{
		// Look for dissappearing games
		LANGameInfo *game = m_games;
		while (game)
		{
			// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
			if (game->getName().compare(GetWindowsWideCharAsWchar(msg->GameToLeave.gameName)) == 0)
			{
				removeGame(game);
				delete game;
				OnGameList(m_games);
				break;
			}
			game = game->getNext();
		}
	}
}

void LANAPI::handleRequestLobbyLeave( LANMessage *msg, UnsignedInt senderIP )
{
	if (m_inLobby)
	{
		LANPlayer *player = m_lobbyPlayers;
		while (player)
		{
			if (player->getIP() == senderIP)
			{
				removePlayer(player);
				delete player;
				OnPlayerList(m_lobbyPlayers);
				break;
			}
			player = player->getNext();
		}
	}
}

void LANAPI::handleSetAccept( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame && !m_currentGame->isGameInProgress())
	{
		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame->getIP(player) == senderIP)
			{
				OnAccept(senderIP, msg->Accept.isAccepted);
				break;
			}
		}
	}
}

void LANAPI::handleHasMap( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame)
	{
		CRC mapNameCRC;
//	mapNameCRC.computeCRC(m_currentGame->getMap().str(), m_currentGame->getMap().getLength());
		AsciiString portableMapName = TheGameState->realMapPathToPortableMapPath(m_currentGame->getMap());
		mapNameCRC.computeCRC(portableMapName.str(), portableMapName.getLength());
		if (mapNameCRC.get() != msg->MapStatus.mapCRC)
		{
			return;
		}

		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame->getIP(player) == senderIP)
			{
				OnHasMap(senderIP, msg->MapStatus.hasMap);
				break;
			}
		}
	}
}

void LANAPI::handleChat( LANMessage *msg, UnsignedInt senderIP )
{
	if (m_inLobby)
	{
		LANPlayer *player;
		if((player=LookupPlayer(senderIP)) != nullptr)
		{
			// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
			OnChat(UnicodeString(player->getName()), player->getIP(), UnicodeString(GetWindowsWideCharAsWchar(msg->Chat.message)), msg->Chat.chatType);
			player->setLastHeard(timeGetTime());
		}
	}
	else
	{
		// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
		if (LookupGame(UnicodeString(GetWindowsWideCharAsWchar(msg->Chat.gameName))) != m_currentGame)
		{
			DEBUG_LOG(("Game '%ls' is not my game", msg->Chat.gameName));
			if (m_currentGame)
			{
				DEBUG_LOG(("Current game is '%ls'", m_currentGame->getName().str()));
			}
			return;
		}

		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame && m_currentGame->getIP(player) == senderIP)
			{
				// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
				OnChat(UnicodeString(GetWindowsWideCharAsWchar(msg->name)), m_currentGame->getIP(player), UnicodeString(GetWindowsWideCharAsWchar(msg->Chat.message)), msg->Chat.chatType);
				break;
			}
		}
	}
}

void LANAPI::handleGameStart( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame && m_currentGame->getIP(0) == senderIP && !m_currentGame->isGameInProgress())
	{
		OnGameStart();
	}
}

void LANAPI::handleGameStartTimer( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame && m_currentGame->getIP(0) == senderIP && !m_currentGame->isGameInProgress())
	{
		OnGameStartTimer(msg->StartTimer.seconds);
	}
}

void LANAPI::handleGameOptions( LANMessage *msg, UnsignedInt senderIP )
{
	if (!m_inLobby && m_currentGame && !m_currentGame->isGameInProgress())
	{
		int player;
		for (player = 0; player < MAX_SLOTS; ++player)
		{
			if (m_currentGame->getIP(player) == senderIP)
			{
				OnGameOptions(senderIP, player, AsciiString(msg->GameOptions.options));
				break;
			}
		}
	}
}

void LANAPI::handleInActive(LANMessage *msg, UnsignedInt senderIP) {
	if (m_inLobby || (m_currentGame == nullptr) || (m_currentGame->isGameInProgress())) {
		return;
	}

	// check to see if we are the host of this game.
	if (m_currentGame->amIHost() == FALSE) {
		return;
	}

	UnicodeString playerName;
	// GeneralsX @bugfix BenderAI 13/02/2026 Wrap WideCharWindows with GetWindowsWideCharAsWchar (fighter19 pattern)
	playerName = UnicodeString(GetWindowsWideCharAsWchar(msg->name));

	Int slotNum = m_currentGame->getSlotNum(playerName);
	if (slotNum < 0)
		return;
	GameSlot *slot = m_currentGame->getSlot(slotNum);
	if (slot == nullptr) {
		return;
	}

	if (senderIP != slot->getIP()) {
		return;
	}

	// don't want to unaccept the host, that's silly.  They can't hit start alt-tabbed anyways.
	if (senderIP == GetLocalIP()) {
		return;
	}

	// only unaccept if the timer hasn't started yet.
	if (m_gameStartTime != 0) {
		return;
	}

	slot->unAccept();
	AsciiString options = GenerateGameOptionsString();
	RequestGameOptions(options, FALSE);
	lanUpdateSlotList();
}
