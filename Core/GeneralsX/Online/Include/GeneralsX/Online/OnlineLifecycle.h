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
//  OnlineLifecycle.h
//  Facade isolating NGMP lifecycle and match hooks from GameEngine/GameLogic/Recorder
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolate engine NGMP hooks
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"

class AsciiString;
class GameInfo;

namespace GeneralsX
{
namespace Online
{

/** Initialize online services when not running headless. */
void initOnlineServices(bool headless);

/** Per-frame update of online services when not running headless. */
void updateOnlineServices(bool headless);

/** Shutdown online services during engine teardown. */
void shutdownOnlineServices();

/** Return the active online GameInfo* (TheNGMPGame) if an NGMP game is active, else nullptr. */
GameInfo *getActiveOnlineGameInfo();

/** Notify online services that map loading started (starts ICE keepalive). */
void onMapLoadStarted();

/** Notify online services that map loading finished (stops ICE keepalive, sends initial match progress). */
void onMapLoadFinished();

/** Notify online services that a replay finished recording (uploads replay when applicable). */
void onReplayFinished(Int gameMode, const AsciiString &recordingDir, const AsciiString &fileName, const AsciiString &extension);

} // namespace Online
} // namespace GeneralsX
