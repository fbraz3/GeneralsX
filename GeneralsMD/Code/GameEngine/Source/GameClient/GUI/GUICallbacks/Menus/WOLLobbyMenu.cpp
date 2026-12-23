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
// FILE: WOLLobbyMenu.cpp
// Author: Chris Huybregts, November 2001
// Description: WOL Lobby Menu
///////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/GameEngine.h"
#include "Common/GameState.h"
#include "Common/MiniLog.h"
#include "Common/MultiplayerSettings.h"
#include "Common/PlayerTemplate.h"
#include "Common/CustomMatchPreferences.h"
#include "Common/version.h"
#include "GameClient/AnimateWindowManager.h"
#include "GameClient/WindowLayout.h"
#include "GameClient/Gadget.h"
#include "GameClient/GameClient.h"
#include "GameClient/Shell.h"
#include "GameClient/ShellHooks.h"
#include "GameClient/KeyDefs.h"
#include "GameClient/GameWindowManager.h"
#include "GameClient/GadgetComboBox.h"
#include "GameClient/GadgetListBox.h"
#include "GameClient/GadgetSlider.h"
#include "GameClient/GadgetTextEntry.h"
#include "GameClient/GameText.h"
#include "GameClient/MessageBox.h"
#include "GameClient/Mouse.h"
#include "GameClient/Display.h"
#include "GameNetwork/GameSpyOverlay.h"
#include "GameClient/GameWindowTransitions.h"

#include "GameLogic/GameLogic.h"

#include "GameClient/LanguageFilter.h"
#include "GameNetwork/GameSpy/BuddyDefs.h"
#include "GameNetwork/GameSpy/GSConfig.h"
#include "GameNetwork/GameSpy/LadderDefs.h"
#include "GameNetwork/GameSpy/PeerDefs.h"
#include "GameNetwork/GameSpy/PeerThread.h"
#include "GameNetwork/GameSpy/PersistentStorageDefs.h"
#include "GameNetwork/GameSpy/PersistentStorageThread.h"
#include "GameNetwork/GameSpy/LobbyUtils.h"
#include "GameNetwork/RankPointValue.h"
#include "GameNetwork/GeneralsOnline/NGMP_interfaces.h"
#include "GameNetwork/GeneralsOnline/NGMP_Helpers.h"

void refreshGameList( Bool forceRefresh = FALSE );
void refreshPlayerList( Bool forceRefresh = FALSE );

#ifdef DEBUG_LOGGING
#define PERF_TEST
static LogClass s_perfLog("Perf.txt");
#define PERF_LOG(x) s_perfLog.log x
#else // DEBUG_LOGGING
#define PERF_LOG(x)
#endif // DEBUG_LOGGING

// PRIVATE DATA ///////////////////////////////////////////////////////////////////////////////////
static Bool isShuttingDown = false;
static Bool buttonPushed = false;
static const char *nextScreen = nullptr;
static Bool raiseMessageBoxes = false;
static time_t gameListRefreshTime = 0;
static const time_t gameListRefreshInterval = 10000;
static time_t playerListRefreshTime = 0;
static const time_t playerListRefreshInterval = 5000;
#if defined(SAGE_USE_NGMP)
#endif

void setUnignoreText( WindowLayout *layout, AsciiString nick, GPProfile id);
static void doSliderTrack(GameWindow *control, Int val);
Bool DontShowMainMenu = FALSE;
enum { COLUMN_PLAYERNAME = 1 };

// window ids ------------------------------------------------------------------------------
static NameKeyType parentWOLLobbyID = NAMEKEY_INVALID;
static NameKeyType buttonBackID = NAMEKEY_INVALID;
static NameKeyType buttonHostID = NAMEKEY_INVALID;
static NameKeyType buttonRefreshID = NAMEKEY_INVALID;
static NameKeyType buttonJoinID = NAMEKEY_INVALID;
static NameKeyType buttonBuddyID = NAMEKEY_INVALID;
static NameKeyType buttonChatID = NAMEKEY_INVALID;
static NameKeyType textEntryChatID = NAMEKEY_INVALID;
static NameKeyType listboxLobbyPlayersID = NAMEKEY_INVALID;
static NameKeyType listboxLobbyChatID = NAMEKEY_INVALID;
static NameKeyType comboLobbyGroupRoomsID = NAMEKEY_INVALID;
//static NameKeyType // sliderChatAdjustID = NAMEKEY_INVALID;

// Window Pointers ------------------------------------------------------------------------
static GameWindow *parentWOLLobby = nullptr;
static GameWindow *buttonBack = nullptr;
static GameWindow *buttonHost = nullptr;
static GameWindow *buttonRefresh = nullptr;
static GameWindow *buttonJoin = nullptr;
static GameWindow *buttonBuddy = nullptr;
static GameWindow *buttonChat = nullptr;
static GameWindow *textEntryChat = nullptr;
static GameWindow *listboxLobbyPlayers = nullptr;
static GameWindow *listboxLobbyChat = nullptr;
static GameWindow *comboLobbyGroupRooms = nullptr;
static GameWindow *parent = nullptr;

static Int groupRoomToJoin = 0;
static Int	initialGadgetDelay = 2;
static Bool justEntered = FALSE;

// GeneralsX @feature fbraz3 16/08/2026 Chat rate-limiter: prevent spam (3s cooldown between messages)
static int64_t s_lobbyLastChatTimeMs = 0;
static const int64_t S_LOBBY_CHAT_INTERVAL_MS = 3000;

// GeneralsX @feature fbraz3 16/08/2026 Relay toggle globals for troubleshooting
bool g_bForceRelay = false;
UnsignedInt m_exeCRCOriginal = 0;

static bool LobbyChatSlowmodeAllowsSend()
{
	using namespace std::chrono;

	int64_t nowMs =
		duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();

	if (nowMs < s_lobbyLastChatTimeMs)
	{
		s_lobbyLastChatTimeMs = 0;
	}

	int64_t delta = nowMs - s_lobbyLastChatTimeMs;
	if (delta < S_LOBBY_CHAT_INTERVAL_MS)
	{
		if (listboxLobbyChat)
		{
			GadgetListBoxAddEntryText(
				listboxLobbyChat,
				UnicodeString(L"You are sending messages too quickly. Please wait a moment."),
				GameMakeColor(255, 0, 0, 255),
				-1,
				-1
			);
		}
		return false;
	}

	s_lobbyLastChatTimeMs = nowMs;
	return true;
}

#if defined(RTS_DEBUG)
Bool g_fakeCRC = FALSE;
Bool g_debugSlots = FALSE;
#endif

std::list<PeerResponse> TheLobbyQueuedUTMs;

// Slash commands -------------------------------------------------------------------------
extern "C" {
int getQR2HostingStatus();
}
extern int isThreadHosting;

Bool handleLobbySlashCommands(UnicodeString uText)
{
	AsciiString message;
	message.translate(uText);

	if (message.getCharAt(0) != '/')
	{
		return FALSE; // not a slash command
	}

	AsciiString remainder = message.str() + 1;
	AsciiString token;
	remainder.nextToken(&token);
	token.toLower();

	if (token == "host")
	{
		UnicodeString s;
		s.format(L"Hosting qr2:%d thread:%d", getQR2HostingStatus(), isThreadHosting);
		TheGameSpyInfo->addText(s, GameSpyColor[GSCOLOR_DEFAULT], nullptr);
		return TRUE; // was a slash command
	}
	else if (token == "me" && uText.getLength()>4)
	{
		UnicodeString msg = UnicodeString(uText.str() + 4); // skip the /me
		NGMP_OnlineServices_RoomsInterface* pRoomsInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_RoomsInterface>();
		if (pRoomsInterface != nullptr)
		{
			pRoomsInterface->SendChatMessageToCurrentRoom(msg, true);
		}
		else
		{
			TheGameSpyInfo->sendChat(UnicodeString(uText.str()+4), TRUE, listboxLobbyPlayers);
		}
		return TRUE; // was a slash command
	}
	else if (token == "help" || token == "commands")
	{
		GadgetListBoxAddEntryText(listboxLobbyChat, UnicodeString(L"The following commands are available:"), GameSpyColor[GSCOLOR_CHAT_NORMAL], -1, -1);
		GadgetListBoxAddEntryText(listboxLobbyChat, UnicodeString(L"/name <value> - Changes your display name - Example: /name General Granger"), GameSpyColor[GSCOLOR_CHAT_NORMAL], -1, -1);
		GadgetListBoxAddEntryText(listboxLobbyChat, UnicodeString(L"/forcerelay - Forces relay-only connections (changes your CRC to isolate)"), GameSpyColor[GSCOLOR_CHAT_NORMAL], -1, -1);
		GadgetListBoxAddEntryText(listboxLobbyChat, UnicodeString(L"/allowrelay - Resets relay mode back to normal"), GameSpyColor[GSCOLOR_CHAT_NORMAL], -1, -1);
		return TRUE; // was a slash command
	}
	else if ((token == "name" && uText.getLength() > 6) || (token == "nick" && uText.getLength() > 6))
	{
		UnicodeString newName(uText.str() + 6); // skip the /name or nick

		if (newName.getLength() < 3 || newName.getLength() > 16)
		{
			GadgetListBoxAddEntryText(listboxLobbyChat, UnicodeString(L"Your new name must be between 3 and 16 characters."), GameMakeColor(255, 0, 0, 255), -1, -1);
		}
		else
		{
			std::shared_ptr<WebSocket> pWS = NGMP_OnlineServicesManager::GetWebSocket();
			if (pWS != nullptr)
			{
				pWS->SendData_ChangeName(newName);
			}
		}
		
		return TRUE; // was a slash command
	}
	// GeneralsX @feature fbraz3 16/08/2026 Relay toggle slash commands for troubleshooting
	else if (token == "forcerelay")
	{
		g_bForceRelay = true;
		m_exeCRCOriginal = TheWritableGlobalData->m_exeCRC;
		TheWritableGlobalData->m_exeCRC = 123456;
		GadgetListBoxAddEntryText(listboxLobbyChat, UnicodeString(L"Relays are now forced on. You will only be able to join lobbies where the same option has been set. Use /allowrelay to reset this"), GameMakeColor(255, 0, 0, 255), -1, -1);
		return TRUE; // was a slash command
	}
	else if (token == "allowrelay")
	{
		g_bForceRelay = false;
		TheWritableGlobalData->m_exeCRC = m_exeCRCOriginal;
		m_exeCRCOriginal = 0;
		GadgetListBoxAddEntryText(listboxLobbyChat, UnicodeString(L"Relays are now optional again. You will only be able to join lobbies where the same option has been set. Use /forcerelay to reset this"), GameMakeColor(255, 0, 0, 255), -1, -1);
		return TRUE; // was a slash command
	}
	else if (token == "refresh")
	{
		// Added 2/19/03 added the game refresh
		refreshGameList(TRUE);
		refreshPlayerList(TRUE);
		return TRUE; // was a slash command
	}
	/*
	if (token == "togglegamelist")
	{
		NameKeyType buttonID = NAMEKEY("WOLCustomLobby.wnd:ButtonGameListToggle");
		GameWindow *button = TheWindowManager->winGetWindowFromId(parent, buttonID);
		if (button)
		{
			button->winHide(!button->winIsHidden());
		}
		return TRUE; // was a slash command
	}
	else if (token == "adjustchat")
	{
		NameKeyType sliderID = NAMEKEY("WOLCustomLobby.wnd:SliderChatAdjust");
		GameWindow *slider = TheWindowManager->winGetWindowFromId(parent, sliderID);
		if (slider)
		{
			slider->winHide(!slider->winIsHidden());
		}
		return TRUE; // was a slash command
	}
	*/
#if defined(RTS_DEBUG)
	else if (token == "fakecrc")
	{
		g_fakeCRC = !g_fakeCRC;
		TheGameSpyInfo->addText(L"Toggled CRC fakery", GameSpyColor[GSCOLOR_DEFAULT], nullptr);
		return TRUE; // was a slash command
	}
	else if (token == "slots")
	{
		g_debugSlots = !g_debugSlots;
		TheGameSpyInfo->addText(L"Toggled SlotList debug", GameSpyColor[GSCOLOR_DEFAULT], nullptr);
		return TRUE; // was a slash command
	}
#endif

	return FALSE; // not a slash command
}

static Bool s_tryingToHostOrJoin = FALSE;
void SetLobbyAttemptHostJoin(Bool start)
{
	s_tryingToHostOrJoin = start;
}

// Tooltips -------------------------------------------------------------------------------

static UnicodeString FormatPlayerNameWithOSIcon(const AsciiString& rawName);

static void playerTooltip(GameWindow *window,
													WinInstanceData *instData,
													UnsignedInt mouse)
{
	Int x, y, row, col;
	x = LOLONGTOSHORT(mouse);
	y = HILONGTOSHORT(mouse);

	GadgetListBoxGetEntryBasedOnXY(window, x, y, row, col);

	if (row == -1 || col == -1)
	{
		TheMouse->setCursorTooltip( UnicodeString::TheEmptyString);
		return;
	}

	UnicodeString uName = GadgetListBoxGetText(window, row, COLUMN_PLAYERNAME);

#if defined(SAGE_USE_NGMP)
	NGMP_OnlineServices_RoomsInterface* pRoomsInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_RoomsInterface>();
	NGMP_OnlineServices_AuthInterface* pAuthInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_AuthInterface>();
	NGMP_OnlineServices_StatsInterface* pStatsInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_StatsInterface>();
	NGMP_OnlineServices_SocialInterface* pSocialInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_SocialInterface>();
	if (pRoomsInterface != nullptr && pAuthInterface != nullptr && pStatsInterface != nullptr && pSocialInterface != nullptr)
	{
		int profileID = static_cast<int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(listboxLobbyPlayers, row, 0)));
		NetworkRoomMember* roomMember = pRoomsInterface->GetRoomMemberFromID(profileID);

		if (col > 0)
		{
			if (roomMember != nullptr)
			{
				int64_t targetUserID = roomMember->user_id;
				pStatsInterface->findPlayerStatsByID(targetUserID, [=](bool bSuccess, PSPlayerStats stats)
					{
						if (!bSuccess)
						{
							TheMouse->setCursorTooltip(UnicodeString(L"Error: 1"), -1, nullptr, 1.5f);
						}
						else
						{
							UnicodeString tooltip = UnicodeString::TheEmptyString;
							if (targetUserID == pAuthInterface->GetUserID())
							{
								tooltip.format(TheGameText->fetch("TOOLTIP:LocalPlayer"), uName.str());
							}
							else
							{
								bool bIsFriend = pSocialInterface->IsUserFriend(targetUserID);
								if (bIsFriend)
								{
									tooltip.format(TheGameText->fetch("TOOLTIP:BuddyPlayer"), uName.str());
								}
								else
								{
									tooltip.format(TheGameText->fetch("TOOLTIP:ProfiledPlayer"), uName.str());
								}
							}

							bool bIgnored = pSocialInterface->IsUserIgnored(targetUserID);
							if (bIgnored)
							{
								tooltip.concat(TheGameText->fetch("TOOLTIP:IgnoredModifier"));
							}

							// GeneralsX @feature fbraz3 16/08/2026 Detailed tooltip: ELO line using wins/losses (no elo_rating field in PSPlayerStats)
							int totalWins = 0;
							int totalLosses = 0;
							int totalDC = 0;
							for (int wi = 0; wi < (int)stats.wins.size(); ++wi) { totalWins += stats.wins[wi]; }
							for (int li = 0; li < (int)stats.losses.size(); ++li) { totalLosses += stats.losses[li]; }
							for (int di = 0; di < (int)stats.discons.size(); ++di) { totalDC += stats.discons[di]; }
							UnicodeString tmp;
							tmp.format(L"\n\nWins: %d  Losses: %d", totalWins, totalLosses);
							tooltip.concat(tmp);

							Int rankPoints = CalculateRank(stats);
							Int rank = 0;
							Int i = 0;
							if (TheRankPointValues != nullptr)
							{
								while (i + 1 < MAX_RANKS && rankPoints >= TheRankPointValues->m_ranks[i + 1])
									++i;
							}
							rank = i;

							// determine favorite side
							Int mostGames = 0;
							Int favorite = 0;
							for (auto it = stats.games.begin(); it != stats.games.end(); ++it)
							{
								if (it->second >= mostGames)
								{
									mostGames = it->second;
									favorite = it->first;
								}
							}

							AsciiString sideName = "GUI:RandomSide";
							if (mostGames > 0)
							{
								if (favorite > 1) // cant be civilian or observer
								{
									const PlayerTemplate* fac = ThePlayerTemplateStore->getNthPlayerTemplate(favorite);
									if (fac)
									{
										sideName.format("SIDE:%s", fac->getSide().str());
									}
								}
							}
							AsciiString rankName;
							rankName.format("GUI:GSRank%d", rank);

							tmp.clear();
							tmp.format(L"\n\nFavorite Side: %ls\nRank: %ls", TheGameText->fetch(sideName).str(), TheGameText->fetch(rankName).str());
							tooltip.concat(tmp);

							// GeneralsX @feature fbraz3 16/08/2026 Detailed stats: streaks and disconnect count
							tmp.clear();
							tmp.format(L"\n\nTotal Wins: %d\nTotal Losses: %d\nTotal Disconnects: %d\n\nCurrent Win Streak: %d\nCurrent Loss Streak: %d\nCurrent Disconnect Streak: %d\n\nLongest Win Streak: %d\nLongest Loss Streak: %d",
								totalWins,
								totalLosses,
								totalDC,
								stats.winsInARow,
								stats.lossesInARow,
								stats.disconsInARow,
								stats.maxWinsInARow,
								stats.maxLossesInARow);
							tooltip.concat(tmp);

							// Admin-only: show User ID for moderation
							if (pRoomsInterface != nullptr && pAuthInterface != nullptr)
							{
								NetworkRoomMember* localMember = pRoomsInterface->GetRoomMemberFromID(pAuthInterface->GetUserID());
								if (localMember != nullptr && localMember->m_bIsAdmin)
								{
									UnicodeString idLine;
									idLine.format(L"\n\nUser ID: %lld", (long long)targetUserID);
									tooltip.concat(idLine);
								}
							}

							TheMouse->setCursorTooltip(tooltip, -1, nullptr, 1.5f);
						}
					}, EStatsRequestPolicy::RESPECT_CACHE_ALLOW_REQUEST);
			}
			else
			{
				TheMouse->setCursorTooltip(UnicodeString(L"Error: 1"), -1, nullptr, 1.5f);
			}
		}
		return;
	}
#endif

	// GeneralsX @bugfix felipebraz 27/09/2026 Resolve non-NGMP player tooltip by profile ID first, then fallback to name
	PlayerInfoMap *playerMap = TheGameSpyInfo ? TheGameSpyInfo->getPlayerInfoMap() : nullptr;
	if (!playerMap)
	{
		TheMouse->setCursorTooltip(UnicodeString::TheEmptyString);
		return;
	}

	PlayerInfo *info = nullptr;
	Int profileID = static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(window, row, 0)));
	if (profileID != 0)
	{
		for (PlayerInfoMap::iterator pIt = playerMap->begin(); pIt != playerMap->end(); ++pIt)
		{
			if (pIt->second.m_profileID == profileID)
			{
				info = &(pIt->second);
				break;
			}
		}
	}
	if (info == nullptr)
	{
		// GeneralsX @bugfix felipebraz 27/09/2026 Match against formatted name for profile-ID-zero players with OS tags
		for (PlayerInfoMap::iterator pIt = playerMap->begin(); pIt != playerMap->end(); ++pIt)
		{
			if (FormatPlayerNameWithOSIcon(pIt->second.m_name).compare(uName) == 0)
			{
				info = &(pIt->second);
				break;
			}
		}
	}
	if (info == nullptr)
	{
		AsciiString aName;
		aName.translate(uName);
		PlayerInfoMap::iterator it = playerMap->find(aName);
		if (it != playerMap->end())
		{
			info = &(it->second);
		}
	}

	if (info == nullptr)
	{
		TheMouse->setCursorTooltip(UnicodeString::TheEmptyString);
		return;
	}

	Bool isLocalPlayer = (TheGameSpyInfo->getLocalName().compareNoCase(info->m_name) == 0);

	if (col == 0)
	{
		if (info->m_preorder)
		{
			TheMouse->setCursorTooltip( TheGameText->fetch("TOOLTIP:LobbyOfficersClub") );
		}
		else
		{
			TheMouse->setCursorTooltip( UnicodeString::TheEmptyString);
		}
		return;
	}

	AsciiString	playerLocale = info->m_locale;
	AsciiString localeIdentifier;
	localeIdentifier.format("WOL:Locale%2.2d", atoi(playerLocale.str()));
	Int					playerWins   = info->m_wins;
	Int					playerLosses = info->m_losses;
	UnicodeString	playerInfo;
	playerInfo.format(TheGameText->fetch("TOOLTIP:PlayerInfo"), TheGameText->fetch(localeIdentifier).str(), playerWins, playerLosses);

	UnicodeString tooltip = UnicodeString::TheEmptyString;
	if (isLocalPlayer)
	{
		tooltip.format(TheGameText->fetch("TOOLTIP:LocalPlayer"), uName.str());
	}
	else
	{
		// not us
		if (TheGameSpyInfo->getBuddyMap()->find(info->m_profileID) != TheGameSpyInfo->getBuddyMap()->end())
		{
			// buddy
			tooltip.format(TheGameText->fetch("TOOLTIP:BuddyPlayer"), uName.str());
		}
		else
		{
			if (info->m_profileID)
			{
				// non-buddy profiled player
				tooltip.format(TheGameText->fetch("TOOLTIP:ProfiledPlayer"), uName.str());
			}
			else
			{
				// non-profiled player
				tooltip.format(TheGameText->fetch("TOOLTIP:GenericPlayer"), uName.str());
			}
		}
	}

	if (info->isIgnored())
	{
		tooltip.concat(TheGameText->fetch("TOOLTIP:IgnoredModifier"));
	}

	if (info->m_profileID)
	{
		tooltip.concat(playerInfo);
	}

	Int rank = 0;
	Int i = 0;
	if (TheRankPointValues)
	{
		while (i + 1 < MAX_RANKS && info->m_rankPoints >= TheRankPointValues->m_ranks[i + 1])
			++i;
		rank = i;
	}
	AsciiString sideName = "GUI:RandomSide";
	if (info->m_side > 0)
	{
		const PlayerTemplate *fac = ThePlayerTemplateStore->getNthPlayerTemplate(info->m_side);
		if (fac)
		{
			sideName.format("SIDE:%s", fac->getSide().str());
		}
	}
	AsciiString rankName;
	rankName.format("GUI:GSRank%d", rank);
	UnicodeString tmp;
	tmp.format(L"\n%ls %ls", TheGameText->fetch(sideName).str(), TheGameText->fetch(rankName).str());
	tooltip.concat(tmp);

	TheMouse->setCursorTooltip( tooltip, -1, nullptr, 1.5f );
}

static void PopulateLobbyFilterComboBox(GameWindow* comboBox)
{
	if (comboBox == nullptr)
		return;

	GadgetComboBoxReset(comboBox);

	Int idx;
	idx = GadgetComboBoxAddEntry(comboBox, UnicodeString(L"Filter: All"),
		GameSpyColor[GSCOLOR_DEFAULT]); GadgetComboBoxSetItemData(comboBox, idx, reinterpret_cast<void*>(static_cast<std::intptr_t>(LOBBY_FILTER_ALL)));
	idx = GadgetComboBoxAddEntry(comboBox, UnicodeString(L"Filter: 1v1"),
		GameSpyColor[GSCOLOR_DEFAULT]); GadgetComboBoxSetItemData(comboBox, idx, reinterpret_cast<void*>(static_cast<std::intptr_t>(LOBBY_FILTER_1V1)));
	idx = GadgetComboBoxAddEntry(comboBox, UnicodeString(L"Filter: Team Games"),
		GameSpyColor[GSCOLOR_DEFAULT]); GadgetComboBoxSetItemData(comboBox, idx, reinterpret_cast<void*>(static_cast<std::intptr_t>(LOBBY_FILTER_TEAM)));
	idx = GadgetComboBoxAddEntry(comboBox, UnicodeString(L"Filter: FFA"),
		GameSpyColor[GSCOLOR_DEFAULT]); GadgetComboBoxSetItemData(comboBox, idx, reinterpret_cast<void*>(static_cast<std::intptr_t>(LOBBY_FILTER_FFA)));
	idx = GadgetComboBoxAddEntry(comboBox, UnicodeString(L"Filter: AOD"),
		GameSpyColor[GSCOLOR_DEFAULT]); GadgetComboBoxSetItemData(comboBox, idx, reinterpret_cast<void*>(static_cast<std::intptr_t>(LOBBY_FILTER_AOD)));

	GadgetComboBoxSetSelectedPos(comboBox, static_cast<Int>(theLobbyFilter));
}

static void populateGroupRoomListbox(GameWindow *lb)
{
	if (!lb)
		return;

	GadgetComboBoxReset(lb);
	Int indexToSelect = -1;
	GroupRoomMap::iterator iter;

	// now populate the combo box
	for (iter = TheGameSpyInfo->getGroupRoomList()->begin(); iter != TheGameSpyInfo->getGroupRoomList()->end(); ++iter)
	{
		GameSpyGroupRoom room = iter->second;
		if (room.m_groupID != TheGameSpyConfig->getQMChannel())
		{
			DEBUG_LOG(("populateGroupRoomListbox(): groupID %d", room.m_groupID));
			if (room.m_groupID == TheGameSpyInfo->getCurrentGroupRoom())
			{
				Int selected = GadgetComboBoxAddEntry(lb, room.m_translatedName, GameSpyColor[GSCOLOR_CURRENTROOM]);
				GadgetComboBoxSetItemData(lb, selected, (void *)(room.m_groupID));
				indexToSelect = selected;
			}
			else
			{
				Int selected = GadgetComboBoxAddEntry(lb, room.m_translatedName, GameSpyColor[GSCOLOR_ROOM]);
				GadgetComboBoxSetItemData(lb, selected, (void *)(room.m_groupID));
			}
		}
		else
		{
			DEBUG_LOG(("populateGroupRoomListbox(): skipping QM groupID %d", room.m_groupID));
		}
	}

	GadgetComboBoxSetSelectedPos(lb, indexToSelect);
}

static const char *const rankNames[] = {
	"Private",
	"Corporal",
	"Sergeant",
	"Lieutenant",
	"Captain",
	"Major",
	"Colonel",
	"General",
	"Brigadier",
	"Commander",
};
static_assert(ARRAY_SIZE(rankNames) == MAX_RANKS, "Incorrect array size");


const Image* LookupSmallRankImage(Int side, Int rankPoints)
{
	if (rankPoints == 0)
		return nullptr;

	Int rank = 0;
	Int i = 0;
	if (TheRankPointValues)
	{
		while (i + 1 < MAX_RANKS && rankPoints >= TheRankPointValues->m_ranks[i + 1])
			++i;
		rank = i;
	}

	if (rank < 0 || rank >= 10)
		return nullptr;

	AsciiString sideStr = "N";
	switch(side)
	{
		case 2:  //USA
		case 5:  //Super Weapon
		case 6:  //Laser
		case 7:  //Air Force
			sideStr = "USA";
			break;

		case 3:  //China
		case 8:  //Tank
		case 9:  //Infantry
		case 10: //Nuke
			sideStr = "CHA";
			break;

		case 4:  //GLA
		case 11: //Toxin
		case 12: //Demolition
		case 13: //Stealth
			sideStr = "GLA";
			break;
	}

	AsciiString fullImageName;
	fullImageName.format("%s-%s", rankNames[rank], sideStr.str());
	const Image *img = TheMappedImageCollection->findImageByName(fullImageName);
	DEBUG_ASSERTLOG(img, ("*** Could not load small rank image '%s' from TheMappedImageCollection!", fullImageName.str()));
	return img;
}

// GeneralsX @feature felipebraz 26/09/2026 Format player display name with Font Awesome OS brand icon
static UnicodeString FormatPlayerNameWithOSIcon(const AsciiString& rawName)
{
	UnicodeString uName;
	AsciiString cleanName = rawName;
	WideChar osIcon = 0;

	if (cleanName.endsWithNoCase(" [MAC]"))
	{
		cleanName = AsciiString(cleanName.str(), cleanName.getLength() - 6);
		osIcon = 0xF179; // fa-apple
	}
	else if (cleanName.endsWithNoCase(" [WIN]"))
	{
		cleanName = AsciiString(cleanName.str(), cleanName.getLength() - 6);
		osIcon = 0xF17A; // fa-windows
	}
	else if (cleanName.endsWithNoCase(" [LNX]"))
	{
		cleanName = AsciiString(cleanName.str(), cleanName.getLength() - 6);
		osIcon = 0xF17C; // fa-linux
	}
	else if (cleanName.endsWithNoCase("[MAC]"))
	{
		cleanName = AsciiString(cleanName.str(), cleanName.getLength() - 5);
		osIcon = 0xF179;
	}
	else if (cleanName.endsWithNoCase("[WIN]"))
	{
		cleanName = AsciiString(cleanName.str(), cleanName.getLength() - 5);
		osIcon = 0xF17A;
	}
	else if (cleanName.endsWithNoCase("[LNX]"))
	{
		cleanName = AsciiString(cleanName.str(), cleanName.getLength() - 5);
		osIcon = 0xF17C;
	}

	uName.translate(cleanName);

	if (osIcon != 0)
	{
		WideChar iconBuf[3];
		iconBuf[0] = ' ';
		iconBuf[1] = osIcon;
		iconBuf[2] = 0;
		uName.concat(iconBuf);
	}

	return uName;
}

static Int insertPlayerInListbox(const PlayerInfo& info, Color color)
{
	UnicodeString uStr = FormatPlayerNameWithOSIcon(info.m_name);

	Int currentRank = info.m_rankPoints;
	Int currentSide = info.m_side;

	Int w = 10;
	if (listboxLobbyPlayers)
	{
		Int colW = GadgetListBoxGetColumnWidth(listboxLobbyPlayers, 0);
		if (colW > 0)
			w = colW;
	}
	Int h = w;

	const Image *rankImg = LookupSmallRankImage(currentSide, currentRank);

	Int index = GadgetListBoxAddEntryImage(listboxLobbyPlayers, rankImg, -1, 0, w, h);
	GadgetListBoxAddEntryText(listboxLobbyPlayers, uStr, color, index, 1);
	GadgetListBoxSetItemData(listboxLobbyPlayers, (void*)(intptr_t)info.m_profileID, index);
	return index;
}


void PopulateLobbyPlayerListbox()
{
	if (!listboxLobbyPlayers)
		return;

#if defined(SAGE_USE_NGMP)
	// GeneralsX @feature GeneralsOnline Populate player roster in custom lobby
	Int maxSelectedItems = GadgetListBoxGetNumEntries(listboxLobbyPlayers);
	Int *selectedIndices = nullptr;
	GadgetListBoxGetSelected(listboxLobbyPlayers, (Int *)(&selectedIndices));
	std::set<Int> selectedProfileIDs;
	std::set<AsciiString> selectedNames;
	UnicodeString uStr;
	Int numSelected = 0;
	for (Int i = 0; i < maxSelectedItems; ++i)
	{
		if (!selectedIndices || selectedIndices[i] < 0)
			break;
		++numSelected;
		Int profileID = static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(listboxLobbyPlayers, selectedIndices[i], 0)));
		if (profileID != 0)
		{
			selectedProfileIDs.insert(profileID);
		}
		AsciiString selectedName;
		uStr = GadgetListBoxGetText(listboxLobbyPlayers, selectedIndices[i], COLUMN_PLAYERNAME);
		selectedName.translate(uStr);
		selectedNames.insert(selectedName);
	}

	Int previousTopIndex = GadgetListBoxGetTopVisibleEntry(listboxLobbyPlayers);
	GadgetListBoxReset(listboxLobbyPlayers);

	std::set<Int> indicesToSelect;
	auto lobbyPlayers = NGMP_OnlineServicesManager::getInstance().getLobbyPlayers();

	// Fallback: If roster from server is not populated yet, show local authenticated user
	if (lobbyPlayers.empty()) {
		AsciiString localName = TheGameSpyInfo ? TheGameSpyInfo->getLocalName() : AsciiString::TheEmptyString;
		if (!localName.isEmpty()) {
			NGMPLobbyPlayer lp;
			lp.id = TheGameSpyInfo->getLocalProfileID();
			lp.name = localName.str();
			lp.isAdmin = false;
			lobbyPlayers.push_back(lp);
		}
	}

	for (const auto& p : lobbyPlayers)
	{
		PlayerInfo info;
		info.m_name = p.name.c_str();
		info.m_profileID = static_cast<Int>(p.id);
		info.m_flags = p.isAdmin ? PEER_FLAG_OP : 0;
		Color color = p.isAdmin ? GameSpyColor[GSCOLOR_PLAYER_OWNER] : GameSpyColor[GSCOLOR_PLAYER_NORMAL];
		Int index = insertPlayerInListbox(info, color);

		AsciiString formattedName;
		formattedName.translate(FormatPlayerNameWithOSIcon(info.m_name));

		if ((info.m_profileID != 0 && selectedProfileIDs.find(info.m_profileID) != selectedProfileIDs.end()) ||
		    selectedNames.find(info.m_name) != selectedNames.end() ||
		    selectedNames.find(formattedName) != selectedNames.end())
		{
			indicesToSelect.insert(index);
		}
	}

	if (!indicesToSelect.empty())
	{
		const size_t count = indicesToSelect.size();
		size_t index = 0;
		Int *newIndices = NEW Int[count];
		for (auto idx : indicesToSelect)
		{
			newIndices[index++] = idx;
		}
		GadgetListBoxSetSelected(listboxLobbyPlayers, newIndices, count);
		delete[] newIndices;
	}

	GadgetListBoxSetTopVisibleEntry(listboxLobbyPlayers, previousTopIndex);
	return;
#else
	// Display players
	PlayerInfoMap *players = TheGameSpyInfo->getPlayerInfoMap();
	PlayerInfoMap::iterator it;
	BuddyInfoMap *buddies = TheGameSpyInfo->getBuddyMap();
	BuddyInfoMap::iterator bIt;
	if (listboxLobbyPlayers)
	{
		// save off old selection
		Int maxSelectedItems = GadgetListBoxGetNumEntries(listboxLobbyPlayers);
		Int *selectedIndices;
		GadgetListBoxGetSelected(listboxLobbyPlayers, (Int *)(&selectedIndices));
		std::set<Int> selectedProfileIDs;
		std::set<AsciiString> selectedNames;
		std::set<Int> indicesToSelect;
		UnicodeString uStr;
		Int numSelected = 0;
		Int i=0;
		for (; i<maxSelectedItems; ++i)
		{
			if (selectedIndices[i] < 0)
			{
				break;
			}
			++numSelected;
			Int profileID = static_cast<Int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(listboxLobbyPlayers, selectedIndices[i], 0)));
			if (profileID != 0)
			{
				selectedProfileIDs.insert(profileID);
			}
			AsciiString selectedName;
			uStr = GadgetListBoxGetText(listboxLobbyPlayers, selectedIndices[i], COLUMN_PLAYERNAME);
			selectedName.translate(uStr);
			selectedNames.insert(selectedName);
			DEBUG_LOG(("Saving off old selection %d (%s)", selectedIndices[i], selectedName.str()));
		}

		// save off old top entry
		Int previousTopIndex = GadgetListBoxGetTopVisibleEntry(listboxLobbyPlayers);

		GadgetListBoxReset(listboxLobbyPlayers);

		auto shouldSelect = [&](const PlayerInfo& pInfo) -> bool {
			if (pInfo.m_profileID != 0 && selectedProfileIDs.find(pInfo.m_profileID) != selectedProfileIDs.end())
				return true;
			if (selectedNames.find(pInfo.m_name) != selectedNames.end())
				return true;
			AsciiString formattedName;
			formattedName.translate(FormatPlayerNameWithOSIcon(pInfo.m_name));
			return selectedNames.find(formattedName) != selectedNames.end();
		};

		// Ops
		for (it = players->begin(); it != players->end(); ++it)
		{
			PlayerInfo info = it->second;
			if (info.m_flags & PEER_FLAG_OP || (TheGameSpyConfig && TheGameSpyConfig->isPlayerVIP(info.m_profileID)))
			{
				Int index = insertPlayerInListbox(info, info.isIgnored()?GameSpyColor[GSCOLOR_PLAYER_IGNORED]:GameSpyColor[GSCOLOR_PLAYER_OWNER]);

				if (shouldSelect(info))
				{
					DEBUG_LOG(("Marking index %d (%s) to re-select", index, info.m_name.str()));
					indicesToSelect.insert(index);
				}
			}
		}

		// Buddies
		for (it = players->begin(); it != players->end(); ++it)
		{
			PlayerInfo info = it->second;
			bIt = buddies->find(info.m_profileID);
			if ( !(info.m_flags & PEER_FLAG_OP || (TheGameSpyConfig && TheGameSpyConfig->isPlayerVIP(info.m_profileID))) && bIt != buddies->end() )
			{
				Int index = insertPlayerInListbox(info, info.isIgnored()?GameSpyColor[GSCOLOR_PLAYER_IGNORED]:GameSpyColor[GSCOLOR_PLAYER_BUDDY]);

				if (shouldSelect(info))
				{
					DEBUG_LOG(("Marking index %d (%s) to re-select", index, info.m_name.str()));
					indicesToSelect.insert(index);
				}
			}
		}

		// Everyone else
		for (it = players->begin(); it != players->end(); ++it)
		{
			PlayerInfo info = it->second;
			bIt = buddies->find(info.m_profileID);
			if ( !(info.m_flags & PEER_FLAG_OP || (TheGameSpyConfig && TheGameSpyConfig->isPlayerVIP(info.m_profileID))) && bIt == buddies->end() )
			{
				Int index = insertPlayerInListbox(info, info.isIgnored()?GameSpyColor[GSCOLOR_PLAYER_IGNORED]:GameSpyColor[GSCOLOR_PLAYER_NORMAL]);

				if (shouldSelect(info))
				{
					DEBUG_LOG(("Marking index %d (%s) to re-select", index, info.m_name.str()));
					indicesToSelect.insert(index);
				}
			}
		}

		// restore selection
		if (!indicesToSelect.empty())
		{
			std::set<Int>::const_iterator indexIt = indicesToSelect.begin();
			const size_t count = indicesToSelect.size();
			size_t index = 0;
			Int *newIndices = NEW Int[count];
			while (index < count)
			{
				newIndices[index] = *indexIt;
				DEBUG_LOG(("Queueing up index %d to re-select", *indexIt));
				++index;
				++indexIt;
			}
			GadgetListBoxSetSelected(listboxLobbyPlayers, newIndices, count);
			delete[] newIndices;
		}

		if (indicesToSelect.size() != numSelected)
		{
			TheWindowManager->winSetLoneWindow(nullptr);
		}

		// restore top visible entry
		GadgetListBoxSetTopVisibleEntry(listboxLobbyPlayers, previousTopIndex);
	}
#endif
}

void NGMP_WOLLobbyMenu_CreateLobbyCallback(bool bSuccess)
{
	buttonPushed = true;
	nextScreen = "Menus/GameSpyGameOptionsMenu.wnd";
	TheGameSpyInfo->markAsStagingRoomHost();
	TheGameSpyInfo->setGameOptions();
	TheShell->pop();
}

void NGMP_WOLLobbyMenu_JoinLobbyCallback(EJoinLobbyResult result)
{
	SetLobbyAttemptHostJoin(FALSE);
	if (result == EJoinLobbyResult::JoinLobbyResult_Success)
	{
		buttonPushed = true;
		nextScreen = "Menus/GameSpyGameOptionsMenu.wnd";
		TheGameSpyInfo->markAsStagingRoomJoiner(0);
		TheShell->pop();
	}
	else
	{
		UnicodeString s;
		switch (result)
		{
		case EJoinLobbyResult::JoinLobbyResult_FullRoom:
			s = TheGameText->fetch("GUI:JoinFailedRoomFull");
			break;
		case EJoinLobbyResult::JoinLobbyResult_AnticheatMismatch:
			s = TheGameText->fetchOrSubstitute("GUI:JoinFailedAnticheatMismatch", L"You are running a different anticheat from this lobby host.");
			break;
		case EJoinLobbyResult::JoinLobbyResult_BadPassword:
			s = TheGameText->fetch("GUI:JoinFailedBadPassword");
			break;
		default:
			s = TheGameText->fetch("GUI:JoinFailedDefault");
			break;
		}
		GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), s);
	}
}

//-------------------------------------------------------------------------------------------------
/** Initialize the WOL Lobby Menu */
//-------------------------------------------------------------------------------------------------
void WOLLobbyMenuInit( WindowLayout *layout, void *userData )
{
	NGMP_OnlineServices_LobbyInterface* pLobbyInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_LobbyInterface>();
	if (pLobbyInterface != nullptr)
	{
		pLobbyInterface->LeaveCurrentLobby();
	}

	nextScreen = nullptr;
	buttonPushed = false;
	isShuttingDown = false;

	SetLobbyAttemptHostJoin(FALSE); // not trying to host or join

	gameListRefreshTime = 0;
	playerListRefreshTime = 0;

	parentWOLLobbyID = TheNameKeyGenerator->nameToKey( "WOLCustomLobby.wnd:WOLLobbyMenuParent" );
	parent = TheWindowManager->winGetWindowFromId(nullptr, parentWOLLobbyID);

	buttonBackID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonBack");
	buttonBack = TheWindowManager->winGetWindowFromId(parent, buttonBackID);

	buttonHostID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonHost");
	buttonHost = TheWindowManager->winGetWindowFromId(parent, buttonHostID);

	buttonRefreshID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonRefresh");
	buttonRefresh = TheWindowManager->winGetWindowFromId(parent, buttonRefreshID);

	buttonJoinID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonJoin");
	buttonJoin = TheWindowManager->winGetWindowFromId(parent, buttonJoinID);
	buttonJoin->winEnable(FALSE);

	buttonBuddyID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonBuddy");
	buttonBuddy = TheWindowManager->winGetWindowFromId(parent, buttonBuddyID);

	buttonChatID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ButtonEmote"); // TODO Rename ButtonEmote to ButtonChat in .wnd file
	buttonChat = TheWindowManager->winGetWindowFromId(parent, buttonChatID);

	textEntryChatID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:TextEntryChat");
	textEntryChat = TheWindowManager->winGetWindowFromId(parent, textEntryChatID);

	listboxLobbyPlayersID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ListboxPlayers");
	listboxLobbyPlayers = TheWindowManager->winGetWindowFromId(parent, listboxLobbyPlayersID);
	listboxLobbyPlayers->winSetTooltipFunc(playerTooltip);

	listboxLobbyChatID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ListboxChat");
	listboxLobbyChat = TheWindowManager->winGetWindowFromId(parent, listboxLobbyChatID);
	TheGameSpyInfo->registerTextWindow(listboxLobbyChat);

	comboLobbyGroupRoomsID = TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:ComboBoxGroupRooms");
	comboLobbyGroupRooms = TheWindowManager->winGetWindowFromId(parent, comboLobbyGroupRoomsID);

	GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);

	PopulateLobbyFilterComboBox(comboLobbyGroupRooms);

	// Show Menu
	layout->hide( FALSE );

	NGMP_OnlineServices_RoomsInterface* pRoomsInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_RoomsInterface>();
	if (pLobbyInterface != nullptr && pRoomsInterface != nullptr)
	{
		pLobbyInterface->RegisterForCreateLobbyCallback(NGMP_WOLLobbyMenu_CreateLobbyCallback);
		pLobbyInterface->RegisterForJoinLobbyCallback(NGMP_WOLLobbyMenu_JoinLobbyCallback);
		pRoomsInterface->RegisterForChatCallback([](UnicodeString strMessage, Color color)
			{
				if (listboxLobbyChat)
					GadgetListBoxAddEntryText(listboxLobbyChat, strMessage, color, -1, -1);
			});
		pRoomsInterface->RegisterForRosterNeedsRefreshCallback([]()
			{
				refreshPlayerList(false);
			});
	}

	GrabWindowInfo();

	// animate controls
//	TheShell->registerWithAnimateManager(parent, WIN_ANIMATION_SLIDE_TOP, TRUE);
	TheShell->showShellMap(TRUE);
	if (TheNGMPGame != nullptr)
	{
		TheNGMPGame->reset();
	}
	else
	{
		TheGameSpyGame->reset();
	}

	CustomMatchPreferences pref;
//	GameWindow *slider = TheWindowManager->winGetWindowFromId(parent, sliderChatAdjustID);
//	if (slider)
//	{
//		GadgetSliderSetPosition(slider, pref.getChatSizeSlider());
//		doSliderTrack(slider, pref.getChatSizeSlider());
//	}
//
	if (pref.usesLongGameList())
	{
		ToggleGameListType();
	}

	// Set Keyboard to chat window
	TheWindowManager->winSetFocus( textEntryChat );
	raiseMessageBoxes = true;

	TheLobbyQueuedUTMs.clear();
	justEntered = TRUE;
	initialGadgetDelay = 2;
	GameWindow *win = TheWindowManager->winGetWindowFromId(nullptr, TheNameKeyGenerator->nameToKey("WOLCustomLobby.wnd:GadgetParent"));
	if(win)
		win->winHide(TRUE);
	DontShowMainMenu = TRUE;

#if defined(SAGE_USE_NGMP)
	// GeneralsX @feature GeneralsOnline Enter global lobby room 0 and fetch initial lobby list
	NGMP_OnlineServicesManager::getInstance().changeNetworkRoom(0);
	NGMP_OnlineServicesManager::getInstance().requestLobbyListAsync();
	PopulateLobbyPlayerListbox();
#endif

}

//-------------------------------------------------------------------------------------------------
/** This is called when a shutdown is complete for this menu */
//-------------------------------------------------------------------------------------------------
static void shutdownComplete( WindowLayout *layout )
{

	isShuttingDown = false;

	// hide the layout
	layout->hide( TRUE );

	// our shutdown is complete
	TheShell->shutdownComplete( layout, (nextScreen != nullptr) );

	if (nextScreen != nullptr)
	{
		TheShell->push(nextScreen);
	}

	nextScreen = nullptr;

}

//-------------------------------------------------------------------------------------------------
/** WOL Lobby Menu shutdown method */
//-------------------------------------------------------------------------------------------------
void WOLLobbyMenuShutdown( WindowLayout *layout, void *userData )
{
	NGMP_OnlineServices_LobbyInterface* pLobbyInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_LobbyInterface>();
	if (pLobbyInterface != nullptr)
	{
		pLobbyInterface->DeregisterForCreateLobbyCallback();
		pLobbyInterface->DeregisterForJoinLobbyCallback();
		pLobbyInterface->DeregisterForChatCallback();
		pLobbyInterface->DeregisterForRosterNeedsRefreshCallback();
		pLobbyInterface->DeregisterForSearchForLobbiesCallback();
	}
	// GeneralsX @bugfix fbraz3 23/08/2026 Deregister RoomsInterface callbacks on lobby shutdown
	NGMP_OnlineServices_RoomsInterface* pRoomsInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_RoomsInterface>();
	if (pRoomsInterface != nullptr)
	{
		pRoomsInterface->DeregisterForChatCallback();
		pRoomsInterface->DeregisterForRosterNeedsRefreshCallback();
	}

	CustomMatchPreferences pref;
//	GameWindow *slider = TheWindowManager->winGetWindowFromId(parent, sliderChatAdjustID);
//	if (slider)
//	{
//		pref.setChatSizeSlider(GadgetSliderGetPosition(slider));
//	}
	if (GetGameInfoListBox())
	{
		pref.setUsesLongGameList(FALSE);
	}
	else
	{
		pref.setUsesLongGameList(TRUE);
	}
	pref.write();

	ReleaseWindowInfo();
 
	if (TheGameSpyInfo && listboxLobbyChat)
		TheGameSpyInfo->unregisterTextWindow(listboxLobbyChat);

	//TheGameSpyChat->stopListingGames();
	if (TheGameSpyPeerMessageQueue)
	{
		PeerRequest req;
		req.peerRequestType = PeerRequest::PEERREQUEST_STOPGAMELIST;
		TheGameSpyPeerMessageQueue->addRequest(req);
	}

	listboxLobbyChat = nullptr;
	listboxLobbyPlayers = nullptr;

	isShuttingDown = true;

	// if we are shutting down for an immediate pop, skip the animations
	Bool popImmediate = userData ? *(Bool *)userData : TRUE;
	if( popImmediate )
	{

		shutdownComplete( layout );
		return;

	}

	TheShell->reverseAnimatewindow();
	DontShowMainMenu = FALSE;

	RaiseGSMessageBox();
	TheTransitionHandler->reverse("WOLCustomLobbyFade");

}

static void fillPlayerInfo(const PeerResponse *resp, PlayerInfo *info)
{
	info->m_name			= resp->nick.c_str();
	info->m_profileID	= resp->player.profileID;
	info->m_flags			= resp->player.flags;
	info->m_wins			= resp->player.wins;
	info->m_losses		= resp->player.losses;
	info->m_locale		= resp->locale.c_str();
	info->m_rankPoints= resp->player.rankPoints;
	info->m_side			= resp->player.side;
	info->m_preorder	= resp->player.preorder;
}

#ifdef PERF_TEST
static const char* getMessageString(Int t)
{
	switch(t)
	{
		case PeerResponse::PEERRESPONSE_LOGIN:
			return "login";
		case PeerResponse::PEERRESPONSE_DISCONNECT:
			return "disconnect";
		case PeerResponse::PEERRESPONSE_MESSAGE:
			return "message";
		case PeerResponse::PEERRESPONSE_GROUPROOM:
			return "group room";
		case PeerResponse::PEERRESPONSE_STAGINGROOM:
			return "staging room";
		case PeerResponse::PEERRESPONSE_STAGINGROOMPLAYERINFO:
			return "staging room player info";
		case PeerResponse::PEERRESPONSE_JOINGROUPROOM:
			return "group room join";
		case PeerResponse::PEERRESPONSE_CREATESTAGINGROOM:
			return "staging room create";
		case PeerResponse::PEERRESPONSE_JOINSTAGINGROOM:
			return "staging room join";
		case PeerResponse::PEERRESPONSE_PLAYERJOIN:
			return "player join";
		case PeerResponse::PEERRESPONSE_PLAYERLEFT:
			return "player part";
		case PeerResponse::PEERRESPONSE_PLAYERCHANGEDNICK:
			return "player nick";
		case PeerResponse::PEERRESPONSE_PLAYERINFO:
			return "player info";
		case PeerResponse::PEERRESPONSE_PLAYERCHANGEDFLAGS:
			return "player flags";
		case PeerResponse::PEERRESPONSE_ROOMUTM:
			return "room UTM";
		case PeerResponse::PEERRESPONSE_PLAYERUTM:
			return "player UTM";
		case PeerResponse::PEERRESPONSE_QUICKMATCHSTATUS:
			return "QM status";
		case PeerResponse::PEERRESPONSE_GAMESTART:
			return "game start";
		case PeerResponse::PEERRESPONSE_FAILEDTOHOST:
			return "host failure";
	}
	return "unknown";
}
#endif // PERF_TEST

//-------------------------------------------------------------------------------------------------
/** refreshGameList
		The Bool is used to force refresh if the refresh button was hit.*/
//-------------------------------------------------------------------------------------------------
void refreshGameList( Bool forceRefresh )
{
	Int refreshInterval = gameListRefreshInterval;

	if (forceRefresh || ((gameListRefreshTime == 0) || ((gameListRefreshTime + refreshInterval) <= timeGetTime())))
	{
#if defined(SAGE_USE_NGMP)
		// GeneralsX @feature GeneralsOnline Periodic async fetch of lobbies from server
		NGMP_OnlineServicesManager::getInstance().requestLobbyListAsync();
		gameListRefreshTime = timeGetTime();
#else
		if (TheGameSpyInfo->hasStagingRoomListChanged())
		{
			RefreshGameListBoxes();
			gameListRefreshTime = timeGetTime();
		} else {
		}
#endif
	}
}
//-------------------------------------------------------------------------------------------------
/** refreshPlayerList
		The Bool is used to force refresh if the refresh button was hit.*/
//-------------------------------------------------------------------------------------------------
void refreshPlayerList( Bool forceRefresh )
{
		Int refreshInterval = playerListRefreshInterval;

		if (forceRefresh ||((playerListRefreshTime == 0) || ((playerListRefreshTime + refreshInterval) <= timeGetTime())))
		{
				PopulateLobbyPlayerListbox();
				playerListRefreshTime = timeGetTime();
		}
}
#if defined(SAGE_USE_NGMP)
static void RefreshNGMPGameListBoxes(const std::vector<NGMPLobby>& lobbies)
{
	GameWindow *win = GetGameListBox();
	if (!win)
		return;

	// clear it out
	GadgetListBoxReset(win);

	Color gameColor = GameSpyColor[GSCOLOR_GAME];

	for (size_t i = 0; i < lobbies.size(); ++i)
	{
		const auto& lobby = lobbies[i];
		if (theLobbyFilter != LOBBY_FILTER_ALL)
		{
			LobbyGameModeFilter mode = detectGameMode(lobby.name);
			if (mode != theLobbyFilter)
				continue;
		}

		// GeneralsX @bugfix khiziresmars 19/12/2026 Decode UTF-8 from Generals Online so non-ASCII text (e.g. Cyrillic) is not garbled.
		UnicodeString uName = NGMP::UTF8ToUnicode(lobby.name);

		Int index = GadgetListBoxAddEntryText(win, uName, gameColor, -1, 0); // COLUMN_NAME
		// GeneralsX @bugfix fbraz3 15/08/2026 Set ItemData to actual lobby.id for joining
		GadgetListBoxSetItemData(win, reinterpret_cast<void*>(static_cast<std::uintptr_t>(lobby.id)), index);

		UnicodeString uMap = NGMP::UTF8ToUnicode(lobby.mapName);

		GadgetListBoxAddEntryText(win, uMap, gameColor, index, 1); // COLUMN_MAP
		GadgetListBoxAddEntryText(win, L" ", gameColor, index, 2); // COLUMN_LADDER

		UnicodeString playersStr;
		playersStr.format(L"%d/%d", lobby.currentPlayers, lobby.maxPlayers);
		GadgetListBoxAddEntryText(win, playersStr, gameColor, index, 3); // COLUMN_NUMPLAYERS

		if (lobby.hasPassword)
		{
			const Image* img = TheMappedImageCollection ? TheMappedImageCollection->findImageByName("Password") : nullptr;
			Int width = 10, height = 10;
			if (img)
			{
				width = img->getImageWidth();
				height = img->getImageHeight();
			}
			GadgetListBoxAddEntryImage(win, img, index, 4, width, height); // COLUMN_PASSWORD
		}
		else
		{
			GadgetListBoxAddEntryText(win, L" ", gameColor, index, 4); // COLUMN_PASSWORD
		}

		GadgetListBoxAddEntryText(win, L" ", gameColor, index, 5); // COLUMN_OBSERVER
		GadgetListBoxAddEntryText(win, L" ", gameColor, index, 6); // COLUMN_USE_STATS
		GadgetListBoxAddEntryText(win, L" ", gameColor, index, 7); // COLUMN_PING
	}
}
#endif

//-------------------------------------------------------------------------------------------------
/** WOL Lobby Menu update method */
//-------------------------------------------------------------------------------------------------
void WOLLobbyMenuUpdate( WindowLayout * layout, void *userData)
{
		if(justEntered)
	{
		if(initialGadgetDelay == 1)
		{
			TheTransitionHandler->remove("MainMenuDefaultMenuLogoFade");
			TheTransitionHandler->setGroup("WOLCustomLobbyFade");
			initialGadgetDelay = 2;
			justEntered = FALSE;
		}
		else
			initialGadgetDelay--;
	}
	if (TheGameLogic->isInShellGame() && TheGameLogic->getFrame() == 1)
	{
		SignalUIInteraction(SHELL_SCRIPT_HOOK_GENERALS_ONLINE_ENTERED_FROM_GAME);
	}


	// We'll only be successful if we've requested to
	if(isShuttingDown && TheShell->isAnimFinished() && TheTransitionHandler->isFinished())
		shutdownComplete(layout);

	if (raiseMessageBoxes)
	{
		RaiseGSMessageBox();
		raiseMessageBoxes = false;
	}

#if defined(SAGE_USE_NGMP)
	// Process NGMP Events
	auto events = NGMP_OnlineServicesManager::getInstance().pollEvents();
	for (const auto& ev : events) {
		if (ev.type == NGMPEvent::EVENT_LOBBY_LIST_UPDATED) {
			RefreshNGMPGameListBoxes(NGMP_OnlineServicesManager::getInstance().getLobbies());
		}
		else if (ev.type == NGMPEvent::EVENT_CHAT_MESSAGE_RECEIVED) {
			// GeneralsX @bugfix khiziresmars 19/12/2026 Decode UTF-8 from Generals Online so non-ASCII text (e.g. Cyrillic) is not garbled.
			UnicodeString uMsg = NGMP::UTF8ToUnicode(ev.payload);
			if (listboxLobbyChat) {
				Int index = GadgetListBoxAddEntryText(listboxLobbyChat, uMsg, GameSpyColor[GSCOLOR_DEFAULT], -1, -1);
				GadgetListBoxSetItemData(listboxLobbyChat, (void*)-1, index);
			} else {
				TheGameSpyInfo->addText(uMsg, GameSpyColor[GSCOLOR_DEFAULT], nullptr);
			}
		}
		else if (ev.type == NGMPEvent::EVENT_PLAYERS_UPDATED) {
			TheGameSpyInfo->getPlayerInfoMap()->clear();
			for (const auto& player : NGMP_OnlineServicesManager::getInstance().getLobbyPlayers()) {
				PlayerInfo info;
				info.m_name = player.name.c_str();
				info.m_profileID = static_cast<Int>(player.id);
				info.m_flags = player.isAdmin ? PEER_FLAG_OP : 0;
				TheGameSpyInfo->getPlayerInfoMap()->insert(std::make_pair(info.m_name, info));
			}
			refreshPlayerList(TRUE);
		}
		else if (ev.type == NGMPEvent::EVENT_LOBBY_JOIN_FAILED || ev.type == NGMPEvent::EVENT_LOBBY_CREATE_FAILED) {
			SetLobbyAttemptHostJoin(FALSE);
			GSMessageBoxOk(TheGameText->fetch("GUI:Error"), TheGameText->fetch("GUI:JoinFailedDefault"), nullptr);
		}
		else if (ev.type == NGMPEvent::EVENT_LOBBY_JOINED || ev.type == NGMPEvent::EVENT_LOBBY_CREATED) {
			SetLobbyAttemptHostJoin(FALSE);
			buttonPushed = true;
			nextScreen = "Menus/GameSpyGameOptionsMenu.wnd";
			// GeneralsX @bugfix fbraz3 12/08/2026 Initialize staging room state BEFORE TheShell->pop().
			// pop() may trigger WOLLobbyMenuShutdown with popImmediate=TRUE (because buttonPushed=true),
			// which synchronously calls shutdownComplete -> TheShell->push -> WOLGameSetupMenuInit.
			// If markAsStagingRoomHost/Joiner were called AFTER pop(), getCurrentStagingRoom() would
			// return nullptr in WOLGameSetupMenuInit, causing a SIGSEGV at game->getSlot(0).
			if (ev.type == NGMPEvent::EVENT_LOBBY_CREATED) {
				fprintf(stderr, "[NGMP] EVENT_LOBBY_CREATED: marking as staging room host before shell pop\n");
				fflush(stderr);
				TheGameSpyInfo->markAsStagingRoomHost();
				TheGameSpyInfo->setGameOptions();
			} else {
				fprintf(stderr, "[NGMP] EVENT_LOBBY_JOINED: marking as staging room joiner before shell pop\n");
				fflush(stderr);
				// Initialize the joined staging room so getCurrentStagingRoom() doesn't return nullptr
				TheGameSpyInfo->markAsStagingRoomJoiner(0);
			}
			TheShell->pop();
		}
	}
#endif

	if (TheShell->isAnimFinished() && TheTransitionHandler->isFinished() && !buttonPushed && TheGameSpyPeerMessageQueue)
	{
		HandleBuddyResponses();
		HandlePersistentStorageResponses();

#ifdef PERF_TEST
		UnsignedInt start = timeGetTime();
		UnsignedInt end = timeGetTime();
		std::list<Int> responses;
		Int numMessages = 0;
#endif // PERF_TEST

		Int allowedMessages = TheGameSpyInfo->getMaxMessagesPerUpdate();
		Bool sawImportantMessage = FALSE;
		Bool shouldRepopulatePlayers = FALSE;
		PeerResponse resp;
		while (allowedMessages-- && !sawImportantMessage && TheGameSpyPeerMessageQueue->getResponse( resp ))
		{
#ifdef PERF_TEST
			++numMessages;
			responses.push_back(resp.peerResponseType);
#endif // PERF_TEST
			switch (resp.peerResponseType)
			{
			case PeerResponse::PEERRESPONSE_JOINGROUPROOM:
				sawImportantMessage = TRUE;
				if (resp.joinGroupRoom.ok)
				{
					//buttonPushed = true;
					TheGameSpyInfo->setCurrentGroupRoom(resp.joinGroupRoom.id);
					TheGameSpyInfo->getPlayerInfoMap()->clear();
					GroupRoomMap::iterator iter = TheGameSpyInfo->getGroupRoomList()->find(resp.joinGroupRoom.id);
					if (iter != TheGameSpyInfo->getGroupRoomList()->end())
					{
						GameSpyGroupRoom room = iter->second;
						UnicodeString msg;
						msg.format(TheGameText->fetch("GUI:LobbyJoined"), room.m_translatedName.str());
						TheGameSpyInfo->addText(msg, GameSpyColor[GSCOLOR_DEFAULT], nullptr);
					}
				}
				else
				{
					DEBUG_LOG(("WOLLobbyMenuUpdate() - joining best group room"));
					TheGameSpyInfo->joinBestGroupRoom();
				}
				populateGroupRoomListbox(comboLobbyGroupRooms);
				shouldRepopulatePlayers = TRUE;
				break;
			case PeerResponse::PEERRESPONSE_PLAYERCHANGEDFLAGS:
				{
					PlayerInfo p;
					fillPlayerInfo(&resp, &p);
					TheGameSpyInfo->updatePlayerInfo(p);
					shouldRepopulatePlayers = TRUE;
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERCHANGEDNICK:
				{
					PlayerInfo p;
					fillPlayerInfo(&resp, &p);
					TheGameSpyInfo->updatePlayerInfo(p);
					shouldRepopulatePlayers = TRUE;
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERINFO:
				{
					PlayerInfo p;
					fillPlayerInfo(&resp, &p);
					TheGameSpyInfo->updatePlayerInfo(p);
					shouldRepopulatePlayers = TRUE;
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERJOIN:
				{
					if (resp.player.roomType == GroupRoom)
					{
						PlayerInfo p;
						fillPlayerInfo(&resp, &p);
						TheGameSpyInfo->updatePlayerInfo(p);
						shouldRepopulatePlayers = TRUE;
					}
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERUTM:
			case PeerResponse::PEERRESPONSE_ROOMUTM:
				{
					DEBUG_LOG(("Putting off a UTM in the lobby"));
					TheLobbyQueuedUTMs.push_back(resp);
				}
				break;
			case PeerResponse::PEERRESPONSE_PLAYERLEFT:
				{
					PlayerInfo p;
					fillPlayerInfo(&resp, &p);
					TheGameSpyInfo->playerLeftGroupRoom(resp.nick.c_str());
					shouldRepopulatePlayers = TRUE;
				}
				break;
			case PeerResponse::PEERRESPONSE_MESSAGE:
				{
					TheGameSpyInfo->addChat(resp.nick.c_str(), resp.message.profileID,
						UnicodeString(resp.text.c_str()), !resp.message.isPrivate, resp.message.isAction, listboxLobbyChat);
				}
				break;
			case PeerResponse::PEERRESPONSE_DISCONNECT:
				{
#if !defined(SAGE_USE_NGMP)
					sawImportantMessage = TRUE;
					UnicodeString title, body;
					AsciiString disconMunkee;
					disconMunkee.format("GUI:GSDisconReason%d", resp.discon.reason);
					title = TheGameText->fetch( "GUI:GSErrorTitle" );
					body = TheGameText->fetch( disconMunkee );
					GameSpyCloseAllOverlays();
					GSMessageBoxOk( title, body );
					TheGameSpyInfo->reset();
					TheShell->pop();
#endif
				}
				break;
			case PeerResponse::PEERRESPONSE_CREATESTAGINGROOM:
				{
					sawImportantMessage = TRUE;
					SetLobbyAttemptHostJoin(FALSE);
					if (resp.createStagingRoom.result == PEERJoinSuccess)
					{
						// Woohoo!  On to our next screen!
						buttonPushed = true;
						nextScreen = "Menus/GameSpyGameOptionsMenu.wnd";
						TheShell->pop();
						TheGameSpyInfo->markAsStagingRoomHost();
						TheGameSpyInfo->setGameOptions();
					}
				}
				break;
			case PeerResponse::PEERRESPONSE_JOINSTAGINGROOM:
				{
					sawImportantMessage = TRUE;
					SetLobbyAttemptHostJoin(FALSE);
					Bool isHostPresent = TRUE;
					if (resp.joinStagingRoom.ok == PEERTrue)
					{
						GameSpyStagingRoom *room = TheGameSpyInfo->getCurrentStagingRoom();
						if (!room)
						{
							isHostPresent = FALSE;
						}
						else
						{
							isHostPresent = FALSE;
							for (Int i=0; i<MAX_SLOTS; ++i)
							{
								AsciiString hostName;
								hostName.translate(room->getConstSlot(0)->getName());
								const char *firstPlayer = resp.stagingRoomPlayerNames[i].c_str();
								if (strcmp(hostName.str(), firstPlayer) == 0)
								{
									DEBUG_LOG(("Saw host %s == %s in slot %d", hostName.str(), firstPlayer, i));
									isHostPresent = TRUE;
								}
							}
						}
					}
					if (resp.joinStagingRoom.ok == PEERTrue && isHostPresent)
					{
						// Woohoo!  On to our next screen!
						buttonPushed = true;
						nextScreen = "Menus/GameSpyGameOptionsMenu.wnd";
						TheShell->pop();
					}
					else
					{
						UnicodeString s;

						switch(resp.joinStagingRoom.result)
						{
						case PEERFullRoom:        // The room is full.
							s = TheGameText->fetch("GUI:JoinFailedRoomFull");
							break;
						case PEERInviteOnlyRoom:  // The room is invite only.
							s = TheGameText->fetch("GUI:JoinFailedInviteOnly");
							break;
						case PEERBannedFromRoom:  // The local user is banned from the room.
							s = TheGameText->fetch("GUI:JoinFailedBannedFromRoom");
							break;
						case PEERBadPassword:     // An incorrect password (or none) was given for a passworded room.
							s = TheGameText->fetch("GUI:JoinFailedBadPassword");
							break;
						case PEERAlreadyInRoom:   // The local user is already in or entering a room of the same type.
							s = TheGameText->fetch("GUI:JoinFailedAlreadyInRoom");
							break;
						case PEERNoConnection:    // Can't join a room if there's no chat connection.
							s = TheGameText->fetch("GUI:JoinFailedNoConnection");
							break;
						default:
							s = TheGameText->fetch("GUI:JoinFailedDefault");
							break;
						}
						GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), s);
						if (groupRoomToJoin)
						{
							DEBUG_LOG(("WOLLobbyMenuUpdate() - rejoining group room %d", groupRoomToJoin));
							TheGameSpyInfo->joinGroupRoom(groupRoomToJoin);
							groupRoomToJoin = 0;
						}
						else
						{
							DEBUG_LOG(("WOLLobbyMenuUpdate() - joining best group room"));
							TheGameSpyInfo->joinBestGroupRoom();
						}
					}
				}
				break;
			case PeerResponse::PEERRESPONSE_STAGINGROOMLISTCOMPLETE:
				TheGameSpyInfo->sawFullGameList();
				break;
			case PeerResponse::PEERRESPONSE_STAGINGROOM:
				{
					GameSpyStagingRoom room;
					switch(resp.stagingRoom.action)
					{
					case PEER_CLEAR:
						TheGameSpyInfo->clearStagingRoomList();
						//TheGameSpyInfo->addText( L"gameList: PEER_CLEAR", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
						break;
					case PEER_ADD:
					case PEER_UPDATE:
					{
						if (resp.stagingRoom.percentComplete == 100)
						{
							TheGameSpyInfo->sawFullGameList();
						}

						//if (ParseAsciiStringToGameInfo(&room, resp.stagingRoomMapName.c_str()))
						//if (ParseAsciiStringToGameInfo(&room, resp.stagingServerGameOptions.c_str()))
						Bool serverOk = TRUE;
						if (resp.stagingRoomMapName.empty())
						{
							serverOk = FALSE;
						}
						// fix for ghost game problem - need to iterate over all resp.stagingRoomPlayerNames[i]
						Bool sawSelf = FALSE;
						//for (Int i=0; i<MAX_SLOTS; ++i)
						//{
							if (TheGameSpyInfo->getLocalName() == resp.stagingRoomPlayerNames[0].c_str())
							{
								sawSelf = TRUE; // don't show ghost games for myself
							}
						//}
						if (sawSelf)
							serverOk = FALSE;

						if (serverOk)
						{
							room.setGameName(UnicodeString(resp.stagingServerName.c_str()));
							room.setID(resp.stagingRoom.id);
							room.setHasPassword(resp.stagingRoom.requiresPassword);
							room.setVersion(resp.stagingRoom.version);
							room.setExeCRC(resp.stagingRoom.exeCRC);
							room.setIniCRC(resp.stagingRoom.iniCRC);
							room.setAllowObservers(resp.stagingRoom.allowObservers);
              room.setUseStats(resp.stagingRoom.useStats);
							room.setPingString(resp.stagingServerPingString.c_str());
							room.setLadderIP(resp.stagingServerLadderIP.c_str());
							room.setLadderPort(resp.stagingRoom.ladderPort);
							room.setReportedNumPlayers(resp.stagingRoom.numPlayers);
							room.setReportedMaxPlayers(resp.stagingRoom.maxPlayers);
							room.setReportedNumObservers(resp.stagingRoom.numObservers);

							Int i;
							AsciiString gsMapName = resp.stagingRoomMapName.c_str();
							AsciiString mapName = "";
							for (i=0; i<gsMapName.getLength(); ++i)
							{
								char c = gsMapName.getCharAt(i);
								if (c != '/')
									mapName.concat(c);
								else
									mapName.concat('\\');
							}
							room.setMap(TheGameState->portableMapPathToRealMapPath(mapName));

							Int numPlayers = 0;
							for (i=0; i<MAX_SLOTS; ++i)
							{
								GameSpyGameSlot *slot = room.getGameSpySlot(i);
								if (slot)
								{
									slot->setWins( resp.stagingRoom.wins[i] );
									slot->setLosses( resp.stagingRoom.losses[i] );
									slot->setProfileID( resp.stagingRoom.profileID[i] );
									slot->setPlayerTemplate( resp.stagingRoom.faction[i] );
									slot->setColor( resp.stagingRoom.color[i] );
									if (resp.stagingRoom.profileID[i] == SLOT_EASY_AI)
									{
										slot->setState(SLOT_EASY_AI);
										++numPlayers;
									}
									else if (resp.stagingRoom.profileID[i] == SLOT_MED_AI)
									{
										slot->setState(SLOT_MED_AI);
										++numPlayers;
									}
									else if (resp.stagingRoom.profileID[i] == SLOT_BRUTAL_AI)
									{
										slot->setState(SLOT_BRUTAL_AI);
										++numPlayers;
									}
									else if (!resp.stagingRoomPlayerNames[i].empty())
									{
										UnicodeString nameUStr;
										nameUStr.translate(resp.stagingRoomPlayerNames[i].c_str());
										slot->setState(SLOT_PLAYER, nameUStr);
										++numPlayers;
									}
									else
									{
										slot->setState(SLOT_OPEN);
									}
								}
							}
							DEBUG_ASSERTCRASH(numPlayers, ("Game had no players!"));
							//DEBUG_LOG(("Saw room: hasPass=%d, allowsObservers=%d", room.getHasPassword(), room.getAllowObservers()));
							if (resp.stagingRoom.action == PEER_ADD)
							{
								TheGameSpyInfo->addStagingRoom(room);
								//TheGameSpyInfo->addText( L"gameList: PEER_ADD", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
							}
							else
							{
								TheGameSpyInfo->updateStagingRoom(room);
								//TheGameSpyInfo->addText( L"gameList: PEER_UPDATE", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
							}
						}
						else
						{
							room.setID(resp.stagingRoom.id);
							TheGameSpyInfo->removeStagingRoom(room);
							//TheGameSpyInfo->addText( L"gameList: PEER_UPDATE FAILED", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
						}
						break;
					}
					case PEER_REMOVE:
						room.setID(resp.stagingRoom.id);
						TheGameSpyInfo->removeStagingRoom(room);
						//TheGameSpyInfo->addText( L"gameList: PEER_REMOVE", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
						break;
					default:
						//TheGameSpyInfo->addText( L"gameList: Unknown", GameSpyColor[GSCOLOR_DEFAULT], listboxLobbyChat );
						break;
					}
				}
				break;
			}
		}
#if 0
		if (shouldRepopulatePlayers)
		{
			PopulateLobbyPlayerListbox();
		}
#else
		refreshPlayerList();
#endif

#ifdef PERF_TEST
		// check performance
		end = timeGetTime();
		PERF_LOG(("Frame time was %d ms", end-start));
		std::list<Int>::const_iterator it;
		for (it = responses.begin(); it != responses.end(); ++it)
		{
			PERF_LOG(("  %s", getMessageString(*it)));
		}
		PERF_LOG((""));
#endif // PERF_TEST

#if 0
// Removed 2-17-03 to pull out into a function so we can do the same checks
		Int refreshInterval = gameListRefreshInterval;

		if ((gameListRefreshTime == 0) || ((gameListRefreshTime + refreshInterval) <= timeGetTime()))
		{
			if (TheGameSpyInfo->hasStagingRoomListChanged())
			{
				//DEBUG_LOG(("################### refreshing game list"));
				//DEBUG_LOG(("gameRefreshTime=%d, refreshInterval=%d, now=%d", gameListRefreshTime, refreshInterval, timeGetTime()));
				RefreshGameListBoxes();
				gameListRefreshTime = timeGetTime();
			} else {
				//DEBUG_LOG(("-"));
			}
		} else {
			//DEBUG_LOG(("gameListRefreshTime: %d refreshInterval: %d", gameListRefreshTime, refreshInterval));
		}
#else
	refreshGameList();
#endif
	}
}

//-------------------------------------------------------------------------------------------------
/** WOL Lobby Menu input callback */
//-------------------------------------------------------------------------------------------------
WindowMsgHandledType WOLLobbyMenuInput( GameWindow *window, UnsignedInt msg,
																			 WindowMsgData mData1, WindowMsgData mData2 )
{
	switch( msg )
	{

		// --------------------------------------------------------------------------------------------
		case GWM_CHAR:
		{
			UnsignedByte key = mData1;
			UnsignedByte state = mData2;
			if (buttonPushed)
				break;

			switch( key )
			{

				// ----------------------------------------------------------------------------------------
				case KEY_ESC:
				{

					//
					// send a simulated selected event to the parent window of the
					// back/exit button
					//
					if( BitIsSet( state, KEY_STATE_UP ) )
					{
						TheWindowManager->winSendSystemMsg( window, GBM_SELECTED,
																							(WindowMsgData)buttonBack, buttonBackID );

					}

					// don't let key fall through anywhere else
					return MSG_HANDLED;

				}

			}

		}

	}

	return MSG_IGNORED;
}

//static void doSliderTrack(GameWindow *control, Int val)
//{
//	Int sliderW, sliderH, sliderX, sliderY;
//	control->winGetPosition(&sliderX, &sliderY);
//	control->winGetSize(&sliderW, &sliderH);
//	Real cursorY = sliderY + (100-val)*0.01f*sliderH;
//
//	extern GameWindow *listboxLobbyGamesSmall;
//	extern GameWindow *listboxLobbyGamesLarge;
//	extern GameWindow *listboxLobbyGameInfo;
//
//	static Int gwsX = 0, gwsY = 0, gwsW = 0, gwsH = 0;
//	static Int gwlX = 0, gwlY = 0, gwlW = 0, gwlH = 0;
//	static Int gwiX = 0, gwiY = 0, gwiW = 0, gwiH = 0;
//	static Int pwX = 0, pwY = 0, pwW = 0, pwH = 0;
//	static Int chatPosX = 0, chatPosY = 0, chatW = 0, chatH = 0;
//	static Int spacing = 0;
//	if (chatPosX == 0)
//	{
//		listboxLobbyChat->winGetPosition(&chatPosX, &chatPosY);
//		listboxLobbyChat->winGetSize(&chatW, &chatH);
//
////		listboxLobbyGamesSmall->winGetPosition(&gwsX, &gwsY);
////		listboxLobbyGamesSmall->winGetSize(&gwsW, &gwsH);
//
//		listboxLobbyGamesLarge->winGetPosition(&gwlX, &gwlY);
//		listboxLobbyGamesLarge->winGetSize(&gwlW, &gwlH);
//
////		listboxLobbyGameInfo->winGetPosition(&gwiX, &gwiY);
////		listboxLobbyGameInfo->winGetSize(&gwiW, &gwiH);
////
//		listboxLobbyPlayers->winGetPosition(&pwX, &pwY);
//		listboxLobbyPlayers->winGetSize(&pwW, &pwH);
//
//		spacing = chatPosY - pwY - pwH;
//	}
//
//	Int newChatY = cursorY;
//	Int newChatH = chatH + chatPosY - newChatY;
//	listboxLobbyChat->winSetPosition(chatPosX, newChatY);
//	listboxLobbyChat->winSetSize(chatW, newChatH);
//
//	Int newH = cursorY - pwY - spacing;
//	listboxLobbyPlayers->winSetSize(pwW, newH);
////	listboxLobbyGamesSmall->winSetSize(gwsW, newH);
//	listboxLobbyGamesLarge->winSetSize(gwlW, newH);
////	listboxLobbyGameInfo->winSetSize(gwiW, newH);


//-------------------------------------------------------------------------------------------------
/** WOL Lobby Menu window system callback */
//-------------------------------------------------------------------------------------------------
WindowMsgHandledType WOLLobbyMenuSystem( GameWindow *window, UnsignedInt msg,
														 WindowMsgData mData1, WindowMsgData mData2 )
{
	UnicodeString txtInput;
	static NameKeyType buttonGameListTypeToggleID = NAMEKEY_INVALID;

	switch( msg )
	{


		//---------------------------------------------------------------------------------------------
		case GWM_CREATE:
			{
				buttonGameListTypeToggleID = NAMEKEY("WOLCustomLobby.wnd:ButtonGameListToggle");
//				sliderChatAdjustID = NAMEKEY("WOLCustomLobby.wnd:SliderChatAdjust");

				break;
			}

		//---------------------------------------------------------------------------------------------
		case GWM_DESTROY:
			{
				break;
			}

		//---------------------------------------------------------------------------------------------
		case GWM_INPUT_FOCUS:
			{
				// if we're givin the opportunity to take the keyboard focus we must say we want it
				if( mData1 == TRUE )
					*(Bool *)mData2 = TRUE;

				return MSG_HANDLED;
			}

		//---------------------------------------------------------------------------------------------
		case GLM_SELECTED:
			{
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				if ( controlID == GetGameListBoxID() )
				{
					int rowSelected = mData2;
					if( rowSelected >= 0 )
					{
						buttonJoin->winEnable(TRUE);
						static UnsignedInt lastFrame = 0;
						static Int lastID = -1;
						UnsignedInt now = TheGameClient->getFrame();

						PeerRequest req;
						req.peerRequestType = PeerRequest::PEERREQUEST_GETEXTENDEDSTAGINGROOMINFO;
						req.stagingRoom.id = (Int)(intptr_t)GadgetListBoxGetItemData(control, rowSelected, 0);

						if (lastID != req.stagingRoom.id || now > lastFrame + 60)
						{
							TheGameSpyPeerMessageQueue->addRequest(req);
						}

						lastID = req.stagingRoom.id;
						lastFrame = now;
					}
					else
					{
						buttonJoin->winEnable(FALSE);
					}
					if (GetGameInfoListBox())
					{
						RefreshGameInfoListBox(GetGameListBox(), GetGameInfoListBox());
					}
				}

				break;
			}

		//---------------------------------------------------------------------------------------------
		case GBM_SELECTED:
			{
				if (buttonPushed)
					break;

				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();

				if (HandleSortButton((NameKeyType)controlID))
					break;

				// If we back out, just bail - we haven't gotten far enough to need to log out
				if ( controlID == buttonBackID )
				{
					if (s_tryingToHostOrJoin)
						break;

					// Leave any group room, then pop off the screen
					TheGameSpyInfo->leaveGroupRoom();

					SetLobbyAttemptHostJoin( TRUE ); // pretend, since we don't want to queue up another action
					buttonPushed = true;
					nextScreen = "Menus/WOLWelcomeMenu.wnd";
					TheShell->pop();

				}
				else if ( controlID == buttonRefreshID )
				{
					// Added 2/17/03 added the game refresh button
					refreshGameList(TRUE);
					refreshPlayerList(TRUE);
				}
				else if ( controlID == buttonHostID )
				{
					if (s_tryingToHostOrJoin)
						break;

					SetLobbyAttemptHostJoin( TRUE );
					TheLobbyQueuedUTMs.clear();
					groupRoomToJoin = TheGameSpyInfo->getCurrentGroupRoom();
					GameSpyOpenOverlay(GSOVERLAY_GAMEOPTIONS);
				}
				else if ( controlID == buttonJoinID )
				{
					if (s_tryingToHostOrJoin)
						break;

					TheLobbyQueuedUTMs.clear();
					// Look for a game to join
					groupRoomToJoin = TheGameSpyInfo->getCurrentGroupRoom();
					Int selected;
					GadgetListBoxGetSelected(GetGameListBox(), &selected);
					if (selected >= 0)
					{
				Int selectedID = (Int)(intptr_t)GadgetListBoxGetItemData(GetGameListBox(), selected);
				if (selectedID >= 0)
						{
#if defined(SAGE_USE_NGMP)
							const auto& lobbies = NGMP_OnlineServicesManager::getInstance().getLobbies();
							const NGMPLobby* targetLobby = nullptr;
							for (const auto& l : lobbies) {
								if (l.id == static_cast<int64_t>(selectedID)) {
									targetLobby = &l;
									break;
								}
							}
							if (targetLobby != nullptr)
							{
								// GeneralsX @bugfix khiziresmars 19/12/2026 Decode UTF-8 from Generals Online so non-ASCII text (e.g. Cyrillic) is not garbled.
								UnicodeString uName = NGMP::UTF8ToUnicode(targetLobby->name);
								TheGameSpyGame->setGameName(uName);
								
								if (targetLobby->hasPassword)
								{
									NGMP_OnlineServices_LobbyInterface* pLobbyInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_LobbyInterface>();
									if (pLobbyInterface != nullptr)
									{
										LobbyEntry entry;
										entry.lobbyID = targetLobby->id;
										entry.name = targetLobby->name;
										entry.map_name = targetLobby->mapName;
										pLobbyInterface->SetLobbyTryingToJoin(entry);
									}
									SetLobbyAttemptHostJoin( TRUE );
									GameSpyOpenOverlay(GSOVERLAY_GAMEPASSWORD);
								}
								else
								{
									NGMP_OnlineServicesManager::getInstance().joinLobbyAsync(targetLobby->id, "");
									SetLobbyAttemptHostJoin( TRUE );
								}
							}
#else
							StagingRoomMap *srm = TheGameSpyInfo->getStagingRoomList();
							StagingRoomMap::iterator srmIt = srm->find(selectedID);
							if (srmIt != srm->end())
							{
								GameSpyStagingRoom *roomToJoin = srmIt->second;
								if (!roomToJoin || roomToJoin->getExeCRC() != TheGlobalData->m_exeCRC || roomToJoin->getIniCRC() != TheGlobalData->m_iniCRC)
								{
									// bad crc.  don't go.
									DEBUG_LOG(("WOLLobbyMenuSystem - CRC mismatch with the game I'm trying to join. My CRC's - EXE:0x%08X INI:0x%08X  Their CRC's - EXE:0x%08x INI:0x%08x", TheGlobalData->m_exeCRC, TheGlobalData->m_iniCRC, roomToJoin->getExeCRC(), roomToJoin->getIniCRC()));
#if defined(RTS_DEBUG)
									if (TheGlobalData->m_netMinPlayers)
									{
										GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), TheGameText->fetch("GUI:JoinFailedCRCMismatch"));
										break;
									}
									else if (g_fakeCRC)
									{
										TheWritableGlobalData->m_exeCRC = roomToJoin->getExeCRC();
										TheWritableGlobalData->m_iniCRC = roomToJoin->getIniCRC();
									}
#else
									GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), TheGameText->fetch("GUI:JoinFailedCRCMismatch"));
									break;
#endif
								}
								Bool unknownLadder = (roomToJoin->getLadderPort() && TheLadderList->findLadder(roomToJoin->getLadderIP(), roomToJoin->getLadderPort()) == nullptr);
								if (unknownLadder)
								{
									GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), TheGameText->fetch("GUI:JoinFailedUnknownLadder"));
									break;
								}
								if (roomToJoin->getNumPlayers() == MAX_SLOTS)
								{
									GSMessageBoxOk(TheGameText->fetch("GUI:JoinFailedDefault"), TheGameText->fetch("GUI:JoinFailedRoomFull"));
									break;
								}
								TheGameSpyInfo->markAsStagingRoomJoiner(selectedID);
								TheGameSpyGame->setGameName(roomToJoin->getGameName());
								TheGameSpyGame->setLadderIP(roomToJoin->getLadderIP());
								TheGameSpyGame->setLadderPort(roomToJoin->getLadderPort());
								SetLobbyAttemptHostJoin( TRUE );
								if (roomToJoin->getHasPassword())
								{
									GameSpyOpenOverlay(GSOVERLAY_GAMEPASSWORD);
								}
								else
								{
									// no password - just join it
									PeerRequest req;
									req.peerRequestType = PeerRequest::PEERREQUEST_JOINSTAGINGROOM;
									req.text = srmIt->second->getGameName().str();
									req.stagingRoom.id = selectedID;
									req.password = "";
									TheGameSpyPeerMessageQueue->addRequest(req);
								}
							}
#endif
						}
						else
						{
							GSMessageBoxOk(TheGameText->fetch("GUI:Error"), TheGameText->fetch("GUI:NoGameInfo"), nullptr);
						}
					}
					else
					{
						GSMessageBoxOk(TheGameText->fetch("GUI:Error"), TheGameText->fetch("GUI:NoGameSelected"), nullptr);
					}
				}
				else if ( controlID == buttonBuddyID )
				{
					GameSpyToggleOverlay( GSOVERLAY_BUDDY );
				}
				else if ( controlID == buttonGameListTypeToggleID )
				{
					ToggleGameListType();
				}
				else if ( controlID == buttonChatID )
				{
				// read the user's input and clear the entry box
					UnicodeString txtInput;
					txtInput.set(GadgetTextEntryGetText( textEntryChat ));
					GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
					txtInput.trim();
					if (!txtInput.isEmpty())
					{
						// Send the message
#if defined(SAGE_USE_NGMP)
						if (!handleLobbySlashCommands(txtInput))
						{
							// GeneralsX @feature fbraz3 23/08/2026 Use RoomsInterface SendChatMessageToCurrentRoom with slowmode and local echo
							if (!LobbyChatSlowmodeAllowsSend())
								break;
							NGMP_OnlineServices_RoomsInterface* pRoomsInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_RoomsInterface>();
							if (pRoomsInterface != nullptr)
							{
								pRoomsInterface->SendChatMessageToCurrentRoom(txtInput, false);
							}
						}
#else
						TheGameSpyInfo->sendChat( txtInput, FALSE, listboxLobbyPlayers ); // 'emote' button now just sends text
#endif
					}
				}

				break;
			}

		//---------------------------------------------------------------------------------------------
		case GCM_SELECTED:
			{
				if (s_tryingToHostOrJoin)
					break;
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				if( controlID == comboLobbyGroupRoomsID )
				{
					Int pos = -1;
					GadgetComboBoxGetSelectedPos(comboLobbyGroupRooms, &pos);
					if (pos >= 0)
						theLobbyFilter = static_cast<LobbyGameModeFilter>(reinterpret_cast<intptr_t>(GadgetComboBoxGetItemData(comboLobbyGroupRooms, pos)));
#if defined(SAGE_USE_NGMP)
					RefreshNGMPGameListBoxes(NGMP_OnlineServicesManager::getInstance().getLobbies());
#else
					RefreshGameListBoxes();
#endif
				}
			}
			break;

		//---------------------------------------------------------------------------------------------
		case GLM_DOUBLE_CLICKED:
			{
				if (buttonPushed)
					break;

				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				if (controlID == GetGameListBoxID())
				{
					int rowSelected = mData2;

					if (rowSelected >= 0)
					{
						GadgetListBoxSetSelected( control, rowSelected );
						GameWindow *button = TheWindowManager->winGetWindowFromId( window, buttonJoinID );

						TheWindowManager->winSendSystemMsg( window, GBM_SELECTED,
																								(WindowMsgData)button, buttonJoinID );
					}
				}
				break;
			}

		//---------------------------------------------------------------------------------------------
		case GLM_RIGHT_CLICKED:
			{
				GameWindow *control = (GameWindow *)mData1;
				Int controlID = control->winGetWindowId();
				RightClickStruct* rc = (RightClickStruct*)mData2;
				WindowLayout* rcLayout = nullptr;
				GameWindow* rcMenu = nullptr;

				if (controlID == listboxLobbyPlayersID)
				{
#if defined(SAGE_USE_NGMP)
					// GeneralsX @feature fbraz3 16/08/2026 NGMP right-click context menu on player list (G4 fix)
					if (rc->pos < 0)
					{
						GadgetListBoxSetSelected(control, -1);
						break;
					}

					NGMP_OnlineServices_RoomsInterface* pRCRoomsInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_RoomsInterface>();
					NGMP_OnlineServices_AuthInterface* pRCAuthInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_AuthInterface>();
					NGMP_OnlineServices_SocialInterface* pRCSocialInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_SocialInterface>();
					if (pRCRoomsInterface != nullptr && pRCAuthInterface != nullptr && pRCSocialInterface != nullptr)
					{
						int profileID = static_cast<int>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(listboxLobbyPlayers, rc->pos, 0)));
						NetworkRoomMember* roomMember = pRCRoomsInterface->GetRoomMemberFromID(profileID);

						if (roomMember != nullptr)
						{
							AsciiString aName = AsciiString(roomMember->display_name.c_str());
							int64_t localUserID = pRCAuthInterface->GetUserID();
							Bool isBuddy = pRCSocialInterface->IsUserFriend(profileID);

							if (profileID <= 0)
								rcLayout = TheWindowManager->winCreateLayout(AsciiString("Menus/RCNoProfileMenu.wnd"));
							else if (profileID == localUserID)
								rcLayout = TheWindowManager->winCreateLayout(AsciiString("Menus/RCLocalPlayerMenu.wnd"));
							else if (isBuddy)
								rcLayout = TheWindowManager->winCreateLayout(AsciiString("Menus/RCBuddiesMenu.wnd"));
							else
								rcLayout = TheWindowManager->winCreateLayout(AsciiString("Menus/RCNonBuddiesMenu.wnd"));

							if (!rcLayout)
								break;

							GadgetListBoxSetSelected(control, rc->pos);

							rcMenu = rcLayout->getFirstWindow();
							rcMenu->winGetLayout()->runInit();
							rcMenu->winBringToTop();
							rcMenu->winHide(FALSE);
							setUnignoreText(rcLayout, aName, profileID);
							ICoord2D rcSize, rcPos;
							rcMenu->winGetSize(&rcSize.x, &rcSize.y);
							rcPos.x = rc->mouseX;
							rcPos.y = rc->mouseY;
							if (rc->mouseX + rcSize.x > TheDisplay->getWidth())
								rcPos.x = TheDisplay->getWidth() - rcSize.x;
							if (rc->mouseY + rcSize.y > TheDisplay->getHeight())
								rcPos.y = TheDisplay->getHeight() - rcSize.y;
							rcMenu->winSetPosition(rcPos.x, rcPos.y);

							GameSpyRCMenuData* rcData = NEW GameSpyRCMenuData;
							rcData->m_id = profileID;
							rcData->m_nick = aName;
							rcData->m_itemType = (isBuddy) ? ITEM_BUDDY : ITEM_NONBUDDY;
							rcMenu->winSetUserData((void*)rcData);
							TheWindowManager->winSetLoneWindow(rcMenu);
						}
					}
#else
					// Legacy GameSpy right-click menu
					// GeneralsX @bugfix felipebraz 27/09/2026 Resolve profile ID and raw player name consistently in right click menu
					GPProfile profileID = static_cast<GPProfile>(reinterpret_cast<intptr_t>(GadgetListBoxGetItemData(control, rc->pos, 0)));
					UnicodeString uRowText = GadgetListBoxGetText(control, rc->pos, COLUMN_PLAYERNAME);
					AsciiString aName;
					PlayerInfoMap *rcPlayerMap = TheGameSpyInfo ? TheGameSpyInfo->getPlayerInfoMap() : nullptr;
					PlayerInfo *rcInfo = nullptr;
					if (rcPlayerMap != nullptr)
					{
						if (profileID != 0)
						{
							for (PlayerInfoMap::iterator pIt = rcPlayerMap->begin(); pIt != rcPlayerMap->end(); ++pIt)
							{
								if (pIt->second.m_profileID == profileID)
								{
									rcInfo = &(pIt->second);
									break;
								}
							}
						}
						if (rcInfo == nullptr)
						{
							for (PlayerInfoMap::iterator pIt = rcPlayerMap->begin(); pIt != rcPlayerMap->end(); ++pIt)
							{
								if (FormatPlayerNameWithOSIcon(pIt->second.m_name).compare(uRowText) == 0)
								{
									rcInfo = &(pIt->second);
									profileID = rcInfo->m_profileID;
									break;
								}
							}
						}
					}
					if (rcInfo != nullptr)
					{
						aName = rcInfo->m_name;
					}
					else
					{
						aName.translate(uRowText);
					}

					Bool isBuddy = FALSE;
					if (profileID <= 0)
						rcLayout = TheWindowManager->winCreateLayout("Menus/RCNoProfileMenu.wnd");
					else
					{
						if (profileID == TheGameSpyInfo->getLocalProfileID())
						{
							rcLayout = TheWindowManager->winCreateLayout("Menus/RCLocalPlayerMenu.wnd");
						}
						else if(TheGameSpyInfo->isBuddy(profileID))
						{
							rcLayout = TheWindowManager->winCreateLayout("Menus/RCBuddiesMenu.wnd");
							isBuddy = TRUE;
						}
						else
							rcLayout = TheWindowManager->winCreateLayout("Menus/RCNonBuddiesMenu.wnd");
					}
					if(!rcLayout)
						break;

					GadgetListBoxSetSelected(control, rc->pos);

					rcMenu = rcLayout->getFirstWindow();
					rcMenu->winGetLayout()->runInit();
					rcMenu->winBringToTop();
					rcMenu->winHide(FALSE);
					setUnignoreText( rcLayout, aName, profileID);
					ICoord2D rcSize, rcPos;
					rcMenu->winGetSize(&rcSize.x, &rcSize.y);
					rcPos.x = rc->mouseX;
					rcPos.y = rc->mouseY;
					if(rc->mouseX + rcSize.x > TheDisplay->getWidth())
						rcPos.x = TheDisplay->getWidth() - rcSize.x;
					if(rc->mouseY + rcSize.y > TheDisplay->getHeight())
						rcPos.y = TheDisplay->getHeight() - rcSize.y;
					rcMenu->winSetPosition(rcPos.x, rcPos.y);

					GameSpyRCMenuData *rcData = NEW GameSpyRCMenuData;
					rcData->m_id = profileID;
					rcData->m_nick = aName;
					rcData->m_itemType = (isBuddy)?ITEM_BUDDY:ITEM_NONBUDDY;
					rcMenu->winSetUserData((void *)rcData);
					TheWindowManager->winSetLoneWindow(rcMenu);
#endif
				}
				else if( controlID == GetGameListBoxID() )
				{
					if(rc->pos < 0)
					{
						GadgetListBoxSetSelected(control, -1);
						break;
					}

				Int selectedID = (Int)(intptr_t)GadgetListBoxGetItemData(control, rc->pos);
					if (selectedID > 0)
					{
						StagingRoomMap *srm = TheGameSpyInfo->getStagingRoomList();
						StagingRoomMap::iterator srmIt = srm->find(selectedID);
						if (srmIt != srm->end())
						{
							GameSpyStagingRoom *theRoom = srmIt->second;
							if (!theRoom)
								break;
							const LadderInfo *linfo = TheLadderList->findLadder(theRoom->getLadderIP(), theRoom->getLadderPort());
							if (linfo)
							{
								rcLayout = TheWindowManager->winCreateLayout("Menus/RCGameDetailsMenu.wnd");
								if (!rcLayout)
									break;

								GadgetListBoxSetSelected(control, rc->pos);

								rcMenu = rcLayout->getFirstWindow();
								rcMenu->winGetLayout()->runInit();
								rcMenu->winBringToTop();
								rcMenu->winHide(FALSE);
								rcMenu->winSetPosition(rc->mouseX, rc->mouseY);

								rcMenu->winSetUserData((void *)selectedID);
								TheWindowManager->winSetLoneWindow(rcMenu);
							}
						}
					}
				}
				break;
			}

//		//---------------------------------------------------------------------------------------------
//		case GSM_SLIDER_TRACK:
//		{
//				if (buttonPushed)
//					break;
//
//			GameWindow *control = (GameWindow *)mData1;
//			Int val = (Int)mData2;
//			Int controlID = control->winGetWindowId();
//			if (controlID == sliderChatAdjustID)
//			{
//				doSliderTrack(control, val);
//			}
//			break;
//		}

		//---------------------------------------------------------------------------------------------
		case GEM_EDIT_DONE:
			{
				if (buttonPushed)
					break;

				// read the user's input and clear the entry box
				UnicodeString txtInput;
				txtInput.set(GadgetTextEntryGetText( textEntryChat ));
				GadgetTextEntrySetText(textEntryChat, UnicodeString::TheEmptyString);
				txtInput.trim();
				if (!txtInput.isEmpty())
				{
					// Send the message
					if (!handleLobbySlashCommands(txtInput))
					{
#if defined(SAGE_USE_NGMP)
						// GeneralsX @feature fbraz3 23/08/2026 Chat slowmode and local echo for room chat
						if (!LobbyChatSlowmodeAllowsSend())
							break;
						NGMP_OnlineServices_RoomsInterface* pChatRoomsInterface = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_RoomsInterface>();
						if (pChatRoomsInterface != nullptr)
						{
							pChatRoomsInterface->SendChatMessageToCurrentRoom(txtInput, false);
						}
#else
						TheGameSpyInfo->sendChat( txtInput, false, listboxLobbyPlayers );
#endif
					}
				}
				break;
			}

		//---------------------------------------------------------------------------------------------
		default:
			return MSG_IGNORED;

	}

	return MSG_HANDLED;
}
