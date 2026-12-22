/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2026 Electronic Arts Inc.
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
//
//  SDL3EmscriptenBridge.cpp
//  Emscripten/WASM browser runtime exports and frame pump isolated from SDL3GameEngine
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolate WASM bridge for clean Generals/ZH sharing
//
////////////////////////////////////////////////////////////////////////////////

#if defined(__EMSCRIPTEN__) && defined(RTS_ZEROHOUR)

#include "SDL3Platform/SDL3GameEngine.h"
#include "Common/ArchiveFile.h"
#include "Common/ArchiveFileSystem.h"
#include "Common/AudioAffect.h"
#include "Common/GameAudio.h"
#include "Common/LocalFileSystem.h"
#include "Common/MessageStream.h"
#include "GameClient/GameClient.h"
#include "GameClient/MapUtil.h"
#include "GameClient/Mouse.h"
#include "GameClient/Shell.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/VictoryConditions.h"
#include "GameNetwork/LANAPICallbacks.h"
#include "GameNetwork/NetworkInterface.h"
#include "GraphicsDriver/GraphicsDriver.h"

#include <emscripten.h>
#include <cstdio>
#include <map>

extern int __argc;
extern char **__argv;
extern void StartPressed();

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXOpenLanMenu()
{
	if (TheShell == nullptr)
		return FALSE;
	TheShell->push("Menus/LanLobbyMenu.wnd", TRUE);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLogicFrame()
{
	return TheGameLogic != nullptr ? TheGameLogic->getFrame() : 0;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanSetIdentity(Int client)
{
	if (TheLAN == nullptr || client < 1 || client > 254)
		return FALSE;
	UnicodeString name;
	name.format(L"Browser%d", client);
	TheLAN->RequestSetName(name);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanSetName(const char *label)
{
	if (TheLAN == nullptr || label == nullptr || label[0] == '\0')
		return FALSE;
	AsciiString ascii(label);
	UnicodeString name;
	name.translate(ascii);
	TheLAN->RequestSetName(name);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanHost()
{
	if (TheLAN == nullptr || TheLAN->GetMyGame() != nullptr)
		return FALSE;
	TheLAN->RequestGameCreate(L"GeneralsX", FALSE);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanJoinFirst()
{
	if (TheLAN == nullptr || TheLAN->GetMyGame() != nullptr)
		return FALSE;
	LANGameInfo *game = TheLAN->LookupGameByListOffset(0);
	if (game == nullptr)
		return FALSE;
	TheLAN->RequestGameJoin(game);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanAccept()
{
	if (TheLAN == nullptr || TheLAN->GetMyGame() == nullptr)
		return FALSE;
	TheLAN->RequestAccept();
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXMouseX()
{
	return TheMouse != nullptr ? TheMouse->getMouseStatus()->pos.x : -1;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXMouseY()
{
	return TheMouse != nullptr ? TheMouse->getMouseStatus()->pos.y : -1;
}

EM_JS(int, GeneralsXEnsureResident, (const char *big, double offset, double size), {
	const ensure = globalThis.__gxEnsure;
	return ensure ? ensure(UTF8ToString(big), offset, size) : 1;
});

extern "C" int GeneralsXFileResident(const char *name)
{
	if (TheGameLogic == nullptr || !TheGameLogic->isInGame() || TheGameLogic->isLoadingMap())
		return 1;
	if (name == nullptr || *name == '\0' || TheArchiveFileSystem == nullptr)
		return 1;
	if (TheLocalFileSystem != nullptr && TheLocalFileSystem->doesFileExist(name))
		return 1;
	AsciiString path(name);
	ArchiveFile *archive = TheArchiveFileSystem->friend_getArchiveFile(path);
	if (archive == nullptr)
		return 1;
	const ArchivedFileInfo *info = archive->friend_getArchivedFileInfo(path);
	if (info == nullptr)
		return 1;
	if (info->m_size <= 512 * 1024)
		return 1;
	// Streamed music (.mp3) is read in small chunks via MA_SOUND_FLAG_STREAM; do not drop it on first trigger.
	if (path.endsWithNoCase(".mp3"))
		return 1;
	return GeneralsXEnsureResident(archive->getName().str(), (double)info->m_offset, (double)info->m_size);
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXSetAudioMuted(Int muted)
{
	if (TheAudio == nullptr)
		return FALSE;
	TheAudio->setVolume(muted ? 0.0f : 1.0f, AudioAffect_All);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXSetPaused(Int paused)
{
	if (TheGameLogic == nullptr || !TheGameLogic->isInGame() || TheGameLogic->isLoadingMap())
		return FALSE;
	if (TheNetwork != nullptr)
		return FALSE;
	const Bool want = paused ? TRUE : FALSE;
	if ((TheGameLogic->isGamePaused() ? TRUE : FALSE) == want)
		return TRUE;
	TheGameLogic->setGamePaused(want);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanSetMapMinPlayers(Int minPlayers)
{
	if (TheLAN == nullptr || TheLAN->GetMyGame() == nullptr || !TheLAN->AmIHost() || TheMapCache == nullptr)
		return FALSE;
	TheMapCache->updateCache();
	const MapMetaData *best = nullptr;
	AsciiString bestName;
	for (std::map<AsciiString, MapMetaData>::iterator it = TheMapCache->begin(); it != TheMapCache->end(); ++it)
	{
		const MapMetaData &meta = it->second;
		if (!meta.m_isMultiplayer || !meta.m_isOfficial || meta.m_numPlayers < minPlayers)
			continue;
		if (best == nullptr || meta.m_numPlayers < best->m_numPlayers)
		{
			best = &it->second;
			bestName = it->first;
		}
	}
	if (best == nullptr)
		return FALSE;
	LANGameInfo *game = TheLAN->GetMyGame();
	game->setMap(bestName);
	game->getSlot(0)->setMapAvailability(true);
	game->setMapCRC(best->m_CRC);
	game->setMapSize(best->m_filesize);
	game->resetStartSpots();
	game->adjustSlotsForMap();
	game->resetAccepted();
	TheLAN->RequestGameOptions(GenerateGameOptionsString(), true);
	printf("GeneralsXLanSetMapMinPlayers: %s (%d players)\n", bestName.str(), best->m_numPlayers);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanSetSlotAI(Int slotIndex, Int difficulty)
{
	if (TheLAN == nullptr || TheLAN->GetMyGame() == nullptr || !TheLAN->AmIHost())
		return FALSE;
	if (slotIndex < 1 || slotIndex >= MAX_SLOTS || difficulty < 0 || difficulty > 3)
		return FALSE;
	LANGameInfo *game = TheLAN->GetMyGame();
	GameSlot *slot = game->getLANSlot(slotIndex);
	if (slot == nullptr || slot->getState() == SLOT_PLAYER)
		return FALSE;
	static const SlotState aiStates[4] = { SLOT_EASY_AI, SLOT_MED_AI, SLOT_BRUTAL_AI, SLOT_MAVERICK_AI };
	slot->setState(aiStates[difficulty]);
	game->resetAccepted();
	TheLAN->RequestGameOptions(GenerateGameOptionsString(), true);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanStart()
{
	if (TheLAN == nullptr || TheLAN->GetMyGame() == nullptr || !TheLAN->AmIHost())
		return FALSE;
	StartPressed();
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanSurrender()
{
	if (TheGameLogic == nullptr || TheGameLogic->getGameMode() != GAME_LAN)
		return FALSE;
	GameMessage *msg = TheMessageStream->appendMessage(GameMessage::MSG_SELF_DESTRUCT);
	msg->appendBooleanArgument(TRUE);
	return TRUE;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanState()
{
	Int state = 0;
	if (TheLAN != nullptr)
		state |= 1;
	if (TheLAN != nullptr && TheLAN->GetMyGame() != nullptr)
		state |= 2;
	if (TheLAN != nullptr && TheLAN->AmIHost())
		state |= 4;
	if (TheLAN != nullptr && TheLAN->GetMyGame() != nullptr && TheLAN->GetMyGame()->isGameInProgress())
		state |= 8;
	if (TheNetwork != nullptr)
		state |= 16;
	if (TheGameLogic != nullptr && TheGameLogic->getGameMode() == GAME_LAN)
		state |= 32;
	if (TheVictoryConditions != nullptr && TheVictoryConditions->getEndFrame() != 0)
		state |= 64;
	if (TheNetwork != nullptr && TheNetwork->sawCRCMismatch())
		state |= 128;
	return state;
}

extern "C" EMSCRIPTEN_KEEPALIVE Int GeneralsXLanEndFrame()
{
	return TheVictoryConditions != nullptr ? TheVictoryConditions->getEndFrame() : 0;
}

static void *s_gxPumpEngine = nullptr;
static Bool s_gxInFrame = FALSE;

extern "C" EMSCRIPTEN_KEEPALIVE void GeneralsXPump(void)
{
	if (s_gxPumpEngine != nullptr)
		SDL3GameEngine::browserFrame(s_gxPumpEngine);
}

void SDL3GameEngine::browserFrame(void *enginePointer)
{
	if (s_gxInFrame)
		return;
	s_gxInFrame = TRUE;
	s_gxPumpEngine = enginePointer;
	SDL3GameEngine *engine = static_cast<SDL3GameEngine *>(enginePointer);
	if (engine->getQuitting())
	{
		s_gxInFrame = FALSE;
		emscripten_cancel_main_loop();
		return;
	}

	const Bool canDraw = GeneralsX::Graphics::canSubmitFrame() ? TRUE : FALSE;
	TheGameClient->setDrawingEnabled(canDraw);
	engine->executeFrame();
	TheGameClient->setDrawingEnabled(TRUE);
	s_gxInFrame = FALSE;
}

#endif // defined(__EMSCRIPTEN__) && defined(RTS_ZEROHOUR)
