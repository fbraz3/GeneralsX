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

// GeneralsX @refactor fbraz3 17/12/2026 Pluggable AI Strategy interface for GeneralsX extensions

#pragma once

#ifndef _GENERALSX_AI_IAISTRATEGY_H_
#define _GENERALSX_AI_IAISTRATEGY_H_

#include "Lib/BaseType.h"
#include "Precompiled/CppMacros.h"

class AIPlayer;
class AISkirmishPlayer;
class Object;
class Player;
class TeamPrototype;
class Xfer;
struct Coord3D;
struct Region2D;
enum ScienceType CPP_11(: Int);
typedef UnsignedByte XferVersion;

namespace GeneralsX
{
namespace AI
{

enum class AIStrategyType : Int
{
	Retail = 0,
	Maverick = 1
};

enum class ScienceAction : Int
{
	Consider = 0,
	Skip = 1,
	WaitAndStop = 2
};

/**
 * Interface for modular AI behavior strategies layered onto AIPlayer/AISkirmishPlayer.
 * Returning nullptr for Retail keeps upstream GameLogic AI paths untouched for replay parity.
 */
class IAIStrategy
{
public:
	virtual ~IAIStrategy() {}

	virtual AIStrategyType getType() const = 0;
	virtual const char *getName() const = 0;

	virtual void onUpdate( AIPlayer &ai ) = 0;
	virtual void onSkirmishUpdate( AISkirmishPlayer &skirmish ) = 0;

	virtual Bool shouldCooperativeRetaliate() const = 0;
	virtual Bool shouldCheckCurrentBuildPlan() const = 0;
	virtual ScienceAction evaluateSciencePurchase( const Player &player, ScienceType science ) const = 0;
	virtual void adjustTeamTimer( UnsignedInt cash, Int &teamTimer, Bool isSkirmish ) const = 0;
	// GeneralsX @bugfix fbraz3 19/12/2026 Allow AIPlayer to defer team building/recruitment while strategy offense is suppressed
	virtual Bool isOffenseSuppressed() const = 0;
	virtual Bool shouldAllowGatheringWorkerFallback() const = 0;
	virtual Bool usesFogFilteredSuperweapons() const = 0;

	virtual Bool computeVisibleEnemyBounds( const AIPlayer &ai, Int playerNdx, Region2D &outBounds ) const = 0;
	virtual Bool refineSuperweaponMilitaryTarget( const AIPlayer &ai, Int playerNdx, Real weaponRadius, Bool targetMilitaryUnits, Int &ioCash, Coord3D &ioBestPos ) const = 0;
	virtual TeamPrototype *selectCandidateTeam( const AIPlayer &ai, TeamPrototype *const *candidates, Int count ) const = 0;
	virtual Bool isSupplySourceAcceptable( AIPlayer &ai, const Object *warehouse, const Coord3D &center, Real radius ) = 0;
	virtual Real scoreEnemyForAcquire( const AISkirmishPlayer &skirmish, Player *enemy, Real distSqr, Bool inBadShape ) const = 0;

	virtual void xferPlayerState( Xfer *xfer, XferVersion version ) = 0;
	virtual void xferSkirmishState( Xfer *xfer, XferVersion version ) = 0;
};

} // namespace AI
} // namespace GeneralsX

#endif // _GENERALSX_AI_IAISTRATEGY_H_
