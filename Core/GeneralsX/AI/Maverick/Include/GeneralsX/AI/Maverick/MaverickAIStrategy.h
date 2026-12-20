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

// GeneralsX @refactor fbraz3 17/12/2026 Modular Maverick AI Strategy extracted from AIPlayer/AISkirmishPlayer

#pragma once

#ifndef _GENERALSX_AI_MAVERICK_STRATEGY_H_
#define _GENERALSX_AI_MAVERICK_STRATEGY_H_

#include "Common/GameCommon.h"
#include "Common/GameType.h"
#include "GeneralsX/AI/AIInfluenceMap.h"
#include "GeneralsX/AI/AIStrategyRegistry.h"
#include "GeneralsX/AI/IAIStrategy.h"

class ThingTemplate;

namespace GeneralsX
{
namespace AI
{

class MaverickAIStrategy : public IAIStrategy
{
public:
	enum { MAX_AI_SCOUTS = 2 };

	MaverickAIStrategy();
	virtual ~MaverickAIStrategy() {}

	virtual AIStrategyType getType() const override { return AIStrategyType::Maverick; }
	virtual const char *getName() const override { return "Maverick"; }

	virtual void onUpdate( AIPlayer &ai ) override;
	virtual void onSkirmishUpdate( AISkirmishPlayer &skirmish ) override;

	virtual Bool shouldCooperativeRetaliate() const override { return TRUE; }
	virtual Bool shouldCheckCurrentBuildPlan() const override { return TRUE; }
	virtual ScienceAction evaluateSciencePurchase( const Player &player, ScienceType science ) const override;
	virtual void adjustTeamTimer( UnsignedInt cash, Int &teamTimer, Bool isSkirmish ) const override;
	// GeneralsX @bugfix fbraz3 19/12/2026 Suppress Maverick offensive actions during cutscenes and General's Challenge grace period
	virtual Bool isOffenseSuppressed() const override;
	virtual Bool shouldAllowGatheringWorkerFallback() const override { return TRUE; }
	virtual Bool usesFogFilteredSuperweapons() const override { return TRUE; }

	virtual Bool computeVisibleEnemyBounds( const AIPlayer &ai, Int playerNdx, Region2D &outBounds ) const override;
	virtual Bool refineSuperweaponMilitaryTarget( const AIPlayer &ai, Int playerNdx, Real weaponRadius, Bool targetMilitaryUnits, Int &ioCash, Coord3D &ioBestPos ) const override;
	virtual TeamPrototype *selectCandidateTeam( const AIPlayer &ai, TeamPrototype *const *candidates, Int count ) const override;
	virtual Bool isSupplySourceAcceptable( AIPlayer &ai, const Object *warehouse, const Coord3D &center, Real radius ) override;
	virtual Real scoreEnemyForAcquire( const AISkirmishPlayer &skirmish, Player *enemy, Real distSqr, Bool inBadShape ) const override;

	virtual void xferPlayerState( Xfer *xfer, XferVersion version ) override;
	virtual void xferSkirmishState( Xfer *xfer, XferVersion version ) override;

private:
	Object *findMaverickUnitFactory( AIPlayer &ai, const ThingTemplate *thing );
	Bool queueMaverickDefaultTeamUnit( AIPlayer &ai, const ThingTemplate *tmpl );
	const ThingTemplate *cheapestScoutTemplate( AIPlayer &ai );
	Bool scoutInQueue( AIPlayer &ai );
	Object *findScout( AIPlayer &ai );
	void queueScout( AIPlayer &ai );
	void countStartIntel( const AIPlayer &aiPlayer, Int *enemies, Int *occupied, Int *unchecked ) const;
	void updateStartIntel( AIPlayer &ai );
	Bool nextScoutTarget( AIPlayer &ai, Int slot, const Coord3D *from, Coord3D *pos );
	void doScouting( AIPlayer &ai );
	void doAdaptiveEconomy( AIPlayer &ai );
	void rebuildInfluence( AIPlayer &ai );
	void doTactics( AIPlayer &ai );
	void doRetreats( AIPlayer &ai );
	const ThingTemplate *cheapestCapturerTemplate( AIPlayer &ai );
	void doCapture( AIPlayer &ai );
	void doHijack( AIPlayer &ai );
	void doSurrender( AISkirmishPlayer &skirmish );

	ObjectID	m_scoutID[MAX_AI_SCOUTS];
	Int			m_scoutTargetFor[MAX_AI_SCOUTS];
	Int			m_scoutTimer;
	UnsignedInt m_scoutSeenFrame[MAX_PLAYER_COUNT];
	UnsignedInt m_startIntelFrame;
	Coord3D		m_maverickLastEnemyPos;
	UnsignedInt m_maverickLastEnemyFrame;
	UnsignedInt m_maverickLastRushFrame;
	// GeneralsX @bugfix fbraz3 19/12/2026 Frame when Maverick may begin offensive actions in General's Challenge
	UnsignedInt m_challengeOffenseReadyFrame;
	Bool		m_startChecked[MAX_PLAYER_COUNT];
	Bool		m_startOccupied[MAX_PLAYER_COUNT];
	Int			m_playerStartNdx[MAX_PLAYER_COUNT];
	Int			m_expansionTimer;
	AIInfluenceMap m_influence;
	ObjectID	m_capturerID;
	ObjectID	m_hijackerID;
	Int			m_tacticsTimer;
	Int			m_retreatTimer;
	Int			m_captureTimer;
	Int			m_hijackTimer;

	UnsignedInt m_hopelessSinceFrame;
	UnsignedInt m_surrenderFrame;
};

const AIStrategyDescriptor &getMaverickDescriptor();

} // namespace AI
} // namespace GeneralsX

#endif // _GENERALSX_AI_MAVERICK_STRATEGY_H_
