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
//  OnlineLifecycle.cpp
//  Implements OnlineLifecycle facade (NGMP when enabled, clean no-ops otherwise)
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolate engine NGMP hooks
//
////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"

#include "GeneralsX/Online/OnlineLifecycle.h"
#include "Common/AsciiString.h"
#include "GameLogic/GameMode.h"

#if defined(SAGE_USE_NGMP)
#if defined(min)
#undef min
#endif
#if defined(max)
#undef max
#endif
#include "GameNetwork/GeneralsOnline/NGMPGame.h"
#include "GameNetwork/GeneralsOnline/NetworkMesh.h"
#include "GameNetwork/GeneralsOnline/OnlineServices_Manager.h"
#include "GameNetwork/GeneralsOnline/OnlineServices_StatsInterface.h"
#endif

namespace GeneralsX
{
namespace Online
{

void initOnlineServices(bool headless)
{
#if defined(SAGE_USE_NGMP)
	if (!headless)
	{
		NGMP_OnlineServicesManager::getInstance().init();
	}
#else
	(void)headless;
#endif
}

void updateOnlineServices(bool headless)
{
#if defined(SAGE_USE_NGMP)
	if (!headless)
	{
		NGMP_OnlineServicesManager::getInstance().update();
	}
#else
	(void)headless;
#endif
}

void shutdownOnlineServices()
{
#if defined(SAGE_USE_NGMP)
	NGMP_OnlineServicesManager::getInstance().shutdown();
#endif
}

GameInfo *getActiveOnlineGameInfo()
{
#if defined(SAGE_USE_NGMP)
	return TheNGMPGame;
#else
	return nullptr;
#endif
}

void onMapLoadStarted()
{
#if defined(SAGE_USE_NGMP)
	// GeneralsX @feature fbraz3 09/09/2026 Keep ICE signaling alive during long map loading
	if (TheNGMPGame)
	{
		NetworkMesh *pMesh = NGMP_OnlineServicesManager::GetNetworkMesh();
		if (pMesh)
		{
			pMesh->StartLoadingKeepalive();
		}
	}
#endif
}

void onMapLoadFinished()
{
#if defined(SAGE_USE_NGMP)
	// GeneralsX @feature fbraz3 09/09/2026 Stop background ICE keepalive now that loading completed
	if (TheNGMPGame)
	{
		NetworkMesh *pMesh = NGMP_OnlineServicesManager::GetNetworkMesh();
		if (pMesh)
		{
			pMesh->StopLoadingKeepalive();
		}

		// GeneralsX @feature fbraz3 03/10/2026 Send initial match progress to resolve Random faction immediately
		NGMP_OnlineServices_StatsInterface *pStats = NGMP_OnlineServicesManager::GetInterface<NGMP_OnlineServices_StatsInterface>();
		if (pStats)
		{
			pStats->SendMatchProgress(true);
		}
	}
#endif
}

void onReplayFinished(Int gameMode, const AsciiString &recordingDir, const AsciiString &fileName, const AsciiString &extension)
{
#if defined(SAGE_USE_NGMP)
	// GeneralsX @bugfix Captain97r 20/12/2026 A previous online lobby can still exist when a skirmish ends.
	if (gameMode == GAME_INTERNET && TheNGMPGame != nullptr)
	{
		AsciiString absoluteReplayPath = recordingDir;
		absoluteReplayPath.concat(fileName);
		if (!absoluteReplayPath.endsWith(extension))
		{
			absoluteReplayPath.concat(extension);
		}

		NGMP_OnlineServicesManager::getInstance().commitReplay(absoluteReplayPath.str());
	}
#else
	(void)gameMode;
	(void)recordingDir;
	(void)fileName;
	(void)extension;
#endif
}

} // namespace Online
} // namespace GeneralsX
