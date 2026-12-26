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

#include "PreRTS.h"
#include "Common/ActionManager.h"
#include "Common/BuildAssistant.h"
#include "Common/GameMemory.h"
#include "Common/GameState.h"
#include "Common/GlobalData.h"
#include "Common/PerfTimer.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/Recorder.h"
#include "Common/Science.h"
#include "Common/SpecialPower.h"
#include "Common/Team.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "Common/Upgrade.h"
#include "Common/WellKnownKeys.h"
#include "Common/Xfer.h"
#if RTS_ZEROHOUR
#include "Common/PlayerTemplate.h"
#include "GameClient/CampaignManager.h"
#endif
#include "GameClient/ControlBar.h"
#include "GameClient/InGameUI.h"
#include "GameClient/TerrainVisual.h"
#include "GameLogic/AI.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/AIPlayer.h"
#include "GameLogic/AISkirmishPlayer.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Module/AutoHealBehavior.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/ContainModule.h"
#include "GameLogic/Module/DozerAIUpdate.h"
#include "GameLogic/Module/ProductionUpdate.h"
#include "GameLogic/Module/PropagandaTowerBehavior.h"
#include "GameLogic/Module/RebuildHoleBehavior.h"
#include "GameLogic/Module/SpecialPowerModule.h"
#include "GameLogic/Module/SupplyTruckAIUpdate.h"
#include "GameLogic/Module/SupplyWarehouseDockUpdate.h"
#include "GameLogic/Module/UpdateModule.h"
#include "GameLogic/Object.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/ScriptEngine.h"
#include "GameLogic/SidesList.h"
#include "GameLogic/TeamRecruitment.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/VictoryConditions.h"
#include "GameLogic/Weapon.h"
#include "GameNetwork/GameInfo.h"
#include "GeneralsX/AI/Maverick/MaverickAIStrategy.h"

namespace GeneralsX
{
namespace AI
{

//-------------------------------------------------------------------------------------------------
// GeneralsX @bugfix fbraz3 19/12/2026 Cutscene pause, General's Challenge 2-minute offensive grace timer, and scripted defense/sleep guards
static const UnsignedInt kChallengeOffenseGraceFrames = 120 * LOGICFRAMES_PER_SECOND;
// GeneralsX @bugfix fbraz3 19/12/2026 Grant 4 minutes post-cutscene grace specifically against the Boss General
static const UnsignedInt kBossChallengeOffenseGraceFrames = 240 * LOGICFRAMES_PER_SECOND;

static Bool isBossGeneralPlayer( const Player *player )
{
#if RTS_ZEROHOUR
	if( player == nullptr )
		return FALSE;
	if( player->getSide().compareNoCase( "Boss" ) == 0 )
		return TRUE;
	const PlayerTemplate *pt = player->getPlayerTemplate();
	return (pt != nullptr && pt->getName().compareNoCase( "FactionBossGeneral" ) == 0) ? TRUE : FALSE;
#else
	(void)player;
	return FALSE;
#endif
}

static Bool isGeneralsChallengeMatch()
{
#if RTS_ZEROHOUR
	return TheGameLogic != nullptr &&
		TheGameLogic->getGameMode() == GAME_SINGLE_PLAYER &&
		TheCampaignManager != nullptr &&
		TheCampaignManager->getCurrentCampaign() != nullptr &&
		TheCampaignManager->getCurrentCampaign()->m_isChallengeCampaign;
#else
	return FALSE;
#endif
}

static Bool isCutsceneActive()
{
	if( TheScriptEngine != nullptr && TheScriptEngine->isLetterBoxActive() )
		return TRUE;
	// Only inspect client input lock in singleplayer General's Challenge so multiplayer/skirmish remain deterministic
	if( isGeneralsChallengeMatch() && TheInGameUI != nullptr && !TheInGameUI->getInputEnabled() )
		return TRUE;
	return FALSE;
}

static Bool maverickIsProtectedScriptTeam( Team *team )
{
	if( team == nullptr )
		return FALSE;
	const TeamPrototype *proto = team->getPrototype();
	const TeamTemplateInfo *info = proto ? proto->getTemplateInfo() : nullptr;
	return (info != nullptr && (info->m_isBaseDefense || info->m_isPerimeterDefense)) ? TRUE : FALSE;
}

static Bool maverickIsSleepingUnit( Object *unit )
{
	if( unit == nullptr )
		return FALSE;
	AIUpdateInterface *ai = unit->getAI();
	return (ai != nullptr && (ai->getMoodMatrixValue() & MM_Mood_Sleep) != 0) ? TRUE : FALSE;
}

//-------------------------------------------------------------------------------------------------
// GeneralsX @feature fbraz3 25/11/2026 Cooperative target selection cost helper for Maverick Army AI (from CnCGeneralsZH-Reforged)
static Real aiEnemyCost( Real distSqr, Bool crippled, Bool alreadyTargetedByAnotherAI,
						 Bool isAttackingMe, Bool joinAllysTarget )
{
	Real cost = distSqr;

	if( crippled )
		cost *= 0.4f;

	if( alreadyTargetedByAnotherAI )
		cost += joinAllysTarget ? -(250.0f * 250.0f) : (500.0f * 500.0f);
	if( isAttackingMe )
		cost -= 25.0f * 25.0f;

	return (cost < 0.0f) ? 0.0f : cost;
}

//-------------------------------------------------------------------------------------------------
// GeneralsX @feature fbraz3 27/11/2026 Fair scouting helpers for Maverick Army AI (from CnCGeneralsZH-Reforged)
static Real aiScoutScore( UnsignedInt now, UnsignedInt lastSeenFrame, Real distance, UnsignedInt freshFrames )
{
	const UnsignedInt age = now - lastSeenFrame;
	if( lastSeenFrame != 0 && age < freshFrames )
		return 0.0f;
	if( distance < 1.0f )
		distance = 1.0f;
	return WWMath::Div_Safe( (Real)age, distance, 0.0f );
}

//-------------------------------------------------------------------------------------------------
static Real aiStartOccupiedOdds( Int unlocatedEnemies, Int uncheckedPositions )
{
	if( unlocatedEnemies <= 0 || uncheckedPositions <= 0 )
		return 0.0f;
	if( unlocatedEnemies >= uncheckedPositions )
		return 1.0f;
	return WWMath::Div_Safe( (Real)unlocatedEnemies, (Real)uncheckedPositions, 0.0f );
}


// GeneralsX @feature fbraz3 01/12/2026 Fog-of-War reactive team scoring helpers for Maverick AI (Ciclo 2)
static Bool maverickKnowsAbout( const Object *obj, Int observerNdx );
static Bool maverickIsMobileHealer( const Object *obj );

static Bool maverickTemplateHasModule( const ThingTemplate *tmpl, const char *moduleName )
{
	if( tmpl == nullptr || moduleName == nullptr )
		return FALSE;
	const ModuleInfo &modInfo = tmpl->getBehaviorModuleInfo();
	for( Int i = 0; i < modInfo.getCount(); ++i )
	{
		if( modInfo.getNthName( i ) == moduleName )
			return TRUE;
	}
	return FALSE;
}

static Bool maverickTemplateHasContain( const ThingTemplate *tmpl )
{
	if( tmpl == nullptr )
		return FALSE;
	const ModuleInfo &modInfo = tmpl->getBehaviorModuleInfo();
	for( Int i = 0; i < modInfo.getCount(); ++i )
	{
		if( strstr( modInfo.getNthName( i ).str(), "Contain" ) != nullptr )
			return TRUE;
	}
	return FALSE;
}

static Bool maverickTemplateCanAttackAir( const ThingTemplate *tmpl )
{
	if( tmpl == nullptr )
		return FALSE;
	const WeaponTemplateSetVector &sets = tmpl->getWeaponTemplateSets();
	for( size_t s = 0; s < sets.size(); ++s )
	{
		for( Int slot = 0; slot < WEAPONSLOT_COUNT; ++slot )
		{
			const WeaponTemplate *wt = sets[s].getNth( (WeaponSlotType)slot );
			if( wt && (wt->getAntiMask() & WEAPON_ANTI_AIRBORNE_VEHICLE) != 0 )
				return TRUE;
		}
	}
	return FALSE;
}

static Bool maverickTemplatePreferredAgainst( const ThingTemplate *tmpl, KindOfType kind )
{
	if( tmpl == nullptr )
		return FALSE;
	const WeaponTemplateSetVector &sets = tmpl->getWeaponTemplateSets();
	for( size_t s = 0; s < sets.size(); ++s )
	{
		for( Int slot = 0; slot < WEAPONSLOT_COUNT; ++slot )
		{
			if( sets[s].getNthPreferredAgainstMask( (WeaponSlotType)slot ).test( kind ) )
				return TRUE;
		}
	}
	return FALSE;
}

// GeneralsX @feature fbraz3 02/12/2026 Query max unmodified weapon range of a ThingTemplate for siege scoring/injection
static Real maverickTemplateMaxWeaponRange( const ThingTemplate *tmpl )
{
	if( tmpl == nullptr )
		return 0.0f;
	Real maxRange = 0.0f;
	const WeaponTemplateSetVector &sets = tmpl->getWeaponTemplateSets();
	for( size_t s = 0; s < sets.size(); ++s )
	{
		for( Int slot = 0; slot < WEAPONSLOT_COUNT; ++slot )
		{
			const WeaponTemplate *wt = sets[s].getNth( (WeaponSlotType)slot );
			if( wt )
			{
				const Real r = wt->getUnmodifiedAttackRange();
				if( r > maxRange )
					maxRange = r;
			}
		}
	}
	return maxRange;
}

MaverickAIStrategy::MaverickAIStrategy() :
	m_scoutTimer(1),
	m_startIntelFrame(0),
	m_maverickLastEnemyFrame(0),
	m_maverickLastRushFrame(0),
	m_challengeOffenseReadyFrame(0),
	m_expansionTimer(60 * LOGICFRAMES_PER_SECOND),
	m_capturerID(INVALID_ID),
	m_hijackerID(INVALID_ID),
	m_tacticsTimer(LOGICFRAMES_PER_SECOND / 2),
	m_retreatTimer(2 * LOGICFRAMES_PER_SECOND),
	m_captureTimer(5 * LOGICFRAMES_PER_SECOND),
	m_hijackTimer(5 * LOGICFRAMES_PER_SECOND),
	m_hopelessSinceFrame(0),
	m_surrenderFrame(0)
{
	m_maverickLastEnemyPos.zero();
	for( Int i = 0; i < MAX_AI_SCOUTS; ++i )
	{
		m_scoutID[i] = INVALID_ID;
		m_scoutTargetFor[i] = -1;
	}
	for( Int i = 0; i < MAX_PLAYER_COUNT; ++i )
	{
		m_scoutSeenFrame[i] = 0;
		m_startChecked[i] = FALSE;
		m_startOccupied[i] = FALSE;
		m_playerStartNdx[i] = -1;
	}
}

Bool MaverickAIStrategy::isOffenseSuppressed() const
{
	if( isCutsceneActive() )
		return TRUE;
	if( isGeneralsChallengeMatch() )
	{
		const UnsignedInt now = TheGameLogic ? TheGameLogic->getFrame() : 0;
		// Treat both uninitialized (0) and pending V2-V4 migration sentinel (1) as suppressed until onUpdate() resolves graceFrames
		if( m_challengeOffenseReadyFrame == 0 || m_challengeOffenseReadyFrame == 1 || now < m_challengeOffenseReadyFrame )
			return TRUE;
	}
	return FALSE;
}

void MaverickAIStrategy::onUpdate( AIPlayer &aiPlayer )
{
	// GeneralsX @bugfix fbraz3 19/12/2026 Pause Maverick during cutscenes and grant post-cutscene grace in General's Challenge (2m standard, 4m Boss)
	const Bool cutsceneActive = isCutsceneActive();
	if( isGeneralsChallengeMatch() && TheGameLogic != nullptr )
	{
		const UnsignedInt now = TheGameLogic->getFrame();
		const UnsignedInt graceFrames = isBossGeneralPlayer( aiPlayer.m_player )
			? kBossChallengeOffenseGraceFrames
			: kChallengeOffenseGraceFrames;
		if( m_challengeOffenseReadyFrame == 0 )
		{
			m_challengeOffenseReadyFrame = now + graceFrames;
		}
		else if( m_challengeOffenseReadyFrame == 1 )
		{
			// Legacy V2-V4 save migration: apply opponent-aware grace from map start while preserving completed grace periods
			m_challengeOffenseReadyFrame = graceFrames;
		}
		else if( cutsceneActive && now < m_challengeOffenseReadyFrame )
		{
			m_challengeOffenseReadyFrame = now + graceFrames;
		}
	}
	if( cutsceneActive )
		return;

	const Bool offenseSuppressed = isOffenseSuppressed();
	if( !offenseSuppressed )
		doScouting( aiPlayer );
	doAdaptiveEconomy( aiPlayer );
	doTactics( aiPlayer );
	doRetreats( aiPlayer );
	if( !offenseSuppressed )
	{
		doCapture( aiPlayer );
		doHijack( aiPlayer );
	}
}

void MaverickAIStrategy::onSkirmishUpdate( AISkirmishPlayer &skirmish )
{
	doSurrender( skirmish );
}

ScienceAction MaverickAIStrategy::evaluateSciencePurchase( const Player &player, ScienceType science ) const
{
	// GeneralsX @feature fbraz3 01/12/2026 Skip low-value Repair powers so Maverick buys combat/recon/eco powers
	if( strstr( TheScienceStore->getInternalNameForScience( science ).str(), "Repair" ) != nullptr )
		return ScienceAction::Skip;

	if( !player.hasScience( science ) )
	{
		const Int cost = TheScienceStore->getSciencePurchaseCost( science );
		if( cost > player.getSciencePurchasePoints() )
			return ScienceAction::WaitAndStop;
	}
	return ScienceAction::Consider;
}

void MaverickAIStrategy::adjustTeamTimer( UnsignedInt cash, Int &teamTimer, Bool isSkirmish ) const
{
	// GeneralsX @bugfix fbraz3 19/12/2026 Hold scripted Challenge team timer above zero while offense is suppressed so tryToRecruit cannot launch early attack teams
	if( isOffenseSuppressed() )
	{
		if( !isSkirmish && teamTimer < 2 )
			teamTimer = 2;
		return;
	}
	if( cash >= 3000u )
	{
		const Int cap = isSkirmish ? LOGICFRAMES_PER_SECOND : (2 * LOGICFRAMES_PER_SECOND);
		if( teamTimer > cap )
			teamTimer = cap;
	}
}

Bool MaverickAIStrategy::computeVisibleEnemyBounds( const AIPlayer &aiPlayer, Int playerNdx, Region2D &outBounds ) const
{
	outBounds.zero();
	Bool hasVisibleBounds = FALSE;
	Player *enemy = ThePlayerList ? ThePlayerList->getNthPlayer( playerNdx ) : nullptr;
	if( enemy != nullptr )
	{
		const Int observerNdx = aiPlayer.m_player->getPlayerIndex();
		for( Player::PlayerTeamList::const_iterator teamIt = enemy->getPlayerTeams()->begin(); teamIt != enemy->getPlayerTeams()->end(); ++teamIt )
		{
			for( DLINK_ITERATOR<Team> instanceIt = (*teamIt)->iterate_TeamInstanceList(); !instanceIt.done(); instanceIt.advance() )
			{
				Team *team = instanceIt.cur();
				if( !team ) continue;
				for( DLINK_ITERATOR<Object> memberIt = team->iterate_TeamMemberList(); !memberIt.done(); memberIt.advance() )
				{
					Object *pObj = memberIt.cur();
					if( !pObj || pObj->isEffectivelyDead() )
						continue;
					const ObjectShroudStatus shroud = pObj->getShroudedStatus( observerNdx );
					if( pObj->isKindOf( KINDOF_STRUCTURE ) ? (shroud == OBJECTSHROUD_SHROUDED) : (shroud > OBJECTSHROUD_PARTIAL_CLEAR) )
						continue;
					if( pObj->testStatus( OBJECT_STATUS_STEALTHED ) && !pObj->testStatus( OBJECT_STATUS_DETECTED ) )
						continue;
					const Coord3D *p = pObj->getPosition();
					if( !hasVisibleBounds )
					{
						outBounds.lo.x = outBounds.hi.x = p->x;
						outBounds.lo.y = outBounds.hi.y = p->y;
						hasVisibleBounds = TRUE;
					}
					else
					{
						outBounds.uniteWith( p->asCoord2D() );
					}
				}
			}
		}
	}
	return hasVisibleBounds;
}

Bool MaverickAIStrategy::refineSuperweaponMilitaryTarget( const AIPlayer &aiPlayer, Int playerNdx, Real weaponRadius, Bool targetMilitaryUnits, Int &ioCash, Coord3D &ioBestPos ) const
{
	if( !targetMilitaryUnits )
		return FALSE;

	Bool improved = FALSE;
	Player *enemy = ThePlayerList ? ThePlayerList->getNthPlayer( playerNdx ) : nullptr;
	if( enemy != nullptr )
	{
		const Int observerNdx = aiPlayer.m_player->getPlayerIndex();
		std::vector<Int64> testedCells;
		for( Player::PlayerTeamList::const_iterator teamIt = enemy->getPlayerTeams()->begin(); teamIt != enemy->getPlayerTeams()->end(); ++teamIt )
		{
			for( DLINK_ITERATOR<Team> instanceIt = (*teamIt)->iterate_TeamInstanceList(); !instanceIt.done(); instanceIt.advance() )
			{
				Team *team = instanceIt.cur();
				if( !team ) continue;
				for( DLINK_ITERATOR<Object> memberIt = team->iterate_TeamMemberList(); !memberIt.done(); memberIt.advance() )
				{
					Object *pObj = memberIt.cur();
					if( !pObj || pObj->isKindOf( KINDOF_STRUCTURE ) || pObj->isEffectivelyDead() )
						continue;
					if( pObj->isKindOf( KINDOF_AIRCRAFT ) && pObj->isSignificantlyAboveTerrain() )
						continue;
					if( pObj->getShroudedStatus( observerNdx ) > OBJECTSHROUD_PARTIAL_CLEAR )
						continue;
					if( pObj->testStatus( OBJECT_STATUS_STEALTHED ) && !pObj->testStatus( OBJECT_STATUS_DETECTED ) )
						continue;
					Coord3D pos = *pObj->getPosition();
					if( weaponRadius <= 0.0f || !std::isfinite( weaponRadius ) || !std::isfinite( pos.x ) || !std::isfinite( pos.y ) )
						continue;
					const Real qx = WWMath::Div_Safe( pos.x, weaponRadius, 0.0f );
					const Real qy = WWMath::Div_Safe( pos.y, weaponRadius, 0.0f );
					if( !std::isfinite( qx ) || !std::isfinite( qy ) )
						continue;
					const Int gx = REAL_TO_INT_FLOOR( qx );
					const Int gy = REAL_TO_INT_FLOOR( qy );
					const Int64 cellKey = ((Int64)gx << 32) | (UnsignedInt)gy;
					if( std::find( testedCells.begin(), testedCells.end(), cellKey ) != testedCells.end() )
						continue;
					testedCells.push_back( cellKey );
#if RTS_ZEROHOUR
					Int curCash = AIPlayer::getPlayerSuperweaponValue( &pos, playerNdx, 2 * weaponRadius, targetMilitaryUnits, TRUE, observerNdx );
#else
					Int curCash = AIPlayer::getPlayerSuperweaponValue( &pos, playerNdx, 2 * weaponRadius, TRUE, observerNdx );
#endif
					if( curCash > ioCash && curCash > 0 )
					{
						ioCash = curCash;
						ioBestPos = pos;
						improved = TRUE;
					}
					if( testedCells.size() >= 24 )
						break;
				}
				if( testedCells.size() >= 24 )
					break;
			}
			if( testedCells.size() >= 24 )
				break;
		}
	}
	return improved;
}

TeamPrototype *MaverickAIStrategy::selectCandidateTeam( const AIPlayer &aiPlayer, TeamPrototype *const *candidates, Int count ) const
{
	if( count <= 0 || candidates == nullptr )
		return nullptr;

	// GeneralsX @feature fbraz3 01/12/2026 Score candidate teams against Fog-of-War enemy intel and army gaps
	Int enemyAir = 0, enemyStealth = 0, enemyArmor = 0, enemyInfantry = 0;
	Int myCombatGround = 0, myAntiAir = 0, myDetectors = 0, myMobileHealers = 0, myLongRangeSiege = 0;
	const Player *mePlayer = aiPlayer.m_player;
	const Int me = mePlayer->getPlayerIndex();
	static const NameKeyType key_StealthDetectorUpdate = NAMEKEY("StealthDetectorUpdate");

	for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
	{
		if( obj->isEffectivelyDead() || obj->isKindOf( KINDOF_PROJECTILE ) )
			continue;
		if( obj->getControllingPlayer() == mePlayer )
		{
			if( maverickIsMobileHealer( obj ) )
				++myMobileHealers;
			if( !obj->isKindOf( KINDOF_STRUCTURE ) && obj->findUpdateModule( key_StealthDetectorUpdate ) != nullptr )
				++myDetectors;
			if( !obj->isKindOf( KINDOF_STRUCTURE ) && !obj->isKindOf( KINDOF_DOZER ) && !obj->isKindOf( KINDOF_HARVESTER ) )
			{
				if( obj->isKindOf( KINDOF_CAN_ATTACK ) && !obj->isKindOf( KINDOF_AIRCRAFT ) )
					++myCombatGround;
				if( maverickTemplateCanAttackAir( obj->getTemplate() ) )
					++myAntiAir;
				if( !obj->isKindOf( KINDOF_AIRCRAFT ) && maverickTemplateMaxWeaponRange( obj->getTemplate() ) >= 300.0f )
					++myLongRangeSiege;
			}
		}
		else if( mePlayer->getRelationship( obj->getTeam() ) == ENEMIES && maverickKnowsAbout( obj, me ) )
		{
			if( obj->isKindOf( KINDOF_AIRCRAFT ) || obj->isKindOf( KINDOF_FS_AIRFIELD ) )
				++enemyAir;
			if( obj->testStatus( OBJECT_STATUS_STEALTHED ) || obj->isKindOf( KINDOF_STEALTH_GARRISON ) ||
				strstr( obj->getTemplate()->getName().str(), "Palace" ) != nullptr ||
				strstr( obj->getTemplate()->getName().str(), "Propaganda" ) != nullptr )
				++enemyStealth;
			if( obj->isKindOf( KINDOF_VEHICLE ) && obj->isKindOf( KINDOF_CAN_ATTACK ) &&
				!obj->isKindOf( KINDOF_AIRCRAFT ) && !obj->isKindOf( KINDOF_DOZER ) && !obj->isKindOf( KINDOF_HARVESTER ) )
				++enemyArmor;
			if( obj->isKindOf( KINDOF_INFANTRY ) && obj->isKindOf( KINDOF_CAN_ATTACK ) )
				++enemyInfantry;
		}
	}

	const UnsignedInt now = TheGameLogic->getFrame();
	const Bool earlyRushWindow = (now < (UnsignedInt)(240 * LOGICFRAMES_PER_SECOND));
	Int bestScore = -99999;
	std::vector<TeamPrototype *> candArr;
	std::vector<Int> candScores;
	candArr.reserve( count );
	candScores.reserve( count );
	for( Int c = 0; c < count; ++c )
	{
		TeamPrototype *cand = candidates[c];
		const TeamTemplateInfo *tInfo = cand->getTemplateInfo();
		Int score = 0;
		Int totalUnits = 0;
		Bool hasGroundAttacker = FALSE;
		for( Int u = 0; u < tInfo->m_numUnitsInfo; ++u )
		{
			const Int units = tInfo->m_unitsInfo[u].maxUnits;
			if( units <= 0 )
				continue;
			totalUnits += units;
			const ThingTemplate *ut = TheThingFactory->findTemplate( tInfo->m_unitsInfo[u].unitThingName );
			if( ut == nullptr )
				continue;
			const Bool isHealer = !ut->isKindOf( KINDOF_CAN_ATTACK ) && maverickTemplateHasModule( ut, "AutoHealBehavior" );
			const Bool isPureAA = maverickTemplateCanAttackAir( ut ) && !maverickTemplatePreferredAgainst( ut, KINDOF_VEHICLE ) && !maverickTemplatePreferredAgainst( ut, KINDOF_INFANTRY );
			if( ut->isKindOf( KINDOF_CAN_ATTACK ) && !isHealer && !isPureAA )
				hasGroundAttacker = TRUE;
			if( maverickTemplateCanAttackAir( ut ) )
			{
				if( enemyAir > 0 )
					score += (myAntiAir < 2 ? 45 : 25) * units;
				else if( myAntiAir == 0 && now >= (UnsignedInt)(180 * LOGICFRAMES_PER_SECOND) )
					score += 10;
			}
			if( maverickTemplateHasModule( ut, "StealthDetectorUpdate" ) )
			{
				if( enemyStealth > 0 && myDetectors < 2 )
					score += 35;
				else if( !ut->isKindOf( KINDOF_CAN_ATTACK ) && myDetectors >= 1 )
					score -= 35;
			}
			if( !ut->isKindOf( KINDOF_AIRCRAFT ) && maverickTemplateMaxWeaponRange( ut ) >= 300.0f && myCombatGround >= 3 && myLongRangeSiege < 3 )
				score += 35 * units;
			if( maverickTemplatePreferredAgainst( ut, KINDOF_VEHICLE ) && enemyArmor >= 3 )
				score += 20 * units;
			if( maverickTemplatePreferredAgainst( ut, KINDOF_INFANTRY ) && enemyInfantry >= 4 )
				score += 20 * units;
			if( isHealer )
				score += (myMobileHealers == 0 && myCombatGround >= 2 ? 30 : -20);
			if( maverickTemplateHasModule( ut, "PropagandaTowerBehavior" ) )
				score += 15;
			if( maverickTemplateHasContain( ut ) )
				score += 15;
			if( earlyRushWindow )
			{
				if( ut->isKindOf( KINDOF_VEHICLE ) && ut->isKindOf( KINDOF_CAN_ATTACK ) && !ut->isKindOf( KINDOF_AIRCRAFT ) &&
					ut->calcCostToBuild( mePlayer ) <= 1000 )
					score += 20 * units;
				if( maverickTemplateHasContain( ut ) )
					score += 20;
				if( ut->isKindOf( KINDOF_AIRCRAFT ) && ut->isKindOf( KINDOF_CAN_ATTACK ) )
					score += 15 * units;
			}
		}
		// GeneralsX @feature fbraz3 01/12/2026 Avoid picking lone support/AA-only teams as solo attack waves
		if( totalUnits <= 1 && !hasGroundAttacker )
			score -= 100;
		if( score > bestScore )
			bestScore = score;
		candArr.push_back( cand );
		candScores.push_back( score );
	}

	std::vector<TeamPrototype *> bestList;
	for( Int k = 0; k < count; ++k )
	{
		if( candScores[k] >= bestScore - 15 )
			bestList.push_back( candArr[k] );
	}
	if( bestList.empty() )
		bestList.push_back( candArr[0] );

	const Int which = GameLogicRandomValue( 0, (Int)bestList.size() - 1 );
	return bestList[which];
}

Bool MaverickAIStrategy::isSupplySourceAcceptable( AIPlayer &aiPlayer, const Object *warehouse, const Coord3D &center, Real radius )
{
	// GeneralsX @feature fbraz3 02/12/2026 Allow Maverick to expand map-wide to any revealed, safe, unqueued supply source
	if( !m_influence.isBuilt() )
		rebuildInfluence( aiPlayer );
	if( ThePartitionManager && ThePartitionManager->getShroudStatusForPlayer( aiPlayer.m_player->getPlayerIndex(), warehouse->getPosition() ) == CELLSHROUD_SHROUDED )
		return FALSE;
	if( m_influence.enemyAt( center.x, center.y ) > m_influence.friendAt( center.x, center.y ) )
		return FALSE;
	for( BuildListInfo *info = aiPlayer.m_player->getBuildList(); info; info = info->getNext() )
	{
		if( info->getObjectID() != INVALID_ID || !info->isBuildable() )
			continue;
		const ThingTemplate *bt = TheThingFactory->findTemplate( info->getTemplateName() );
		if( bt && bt->isKindOf( KINDOF_CASH_GENERATOR ) &&
			sqr( info->getLocation()->x - center.x ) + sqr( info->getLocation()->y - center.y ) <= sqr( radius ) )
		{
			return FALSE;
		}
	}
	return TRUE;
}

Real MaverickAIStrategy::scoreEnemyForAcquire( const AISkirmishPlayer &skirmish, Player *enemy, Real distSqr, Bool inBadShape ) const
{
	Bool alreadyTargeted = FALSE;
	Player *mePlayer = skirmish.m_player;
	const Bool attackingMe = enemy->isSkirmishAIPlayer() && (enemy->getCurrentEnemy() == mePlayer);
	for( Int k = 0; k < ThePlayerList->getPlayerCount(); ++k )
	{
		Player *somePlayer = ThePlayerList->getNthPlayer( k );
		if( somePlayer == enemy )
			continue;
		if( somePlayer->isSkirmishAIPlayer() && (somePlayer->getCurrentEnemy() == enemy) )
		{
			if( mePlayer->getRelationship( somePlayer->getDefaultTeam() ) == ALLIES )
				alreadyTargeted = TRUE;
		}
	}
	// GeneralsX @feature fbraz3 25/11/2026 Maverick Army converges on allied targets and finishes crippled foes
	return aiEnemyCost( distSqr, inBadShape, alreadyTargeted, attackingMe, TRUE );
}

void MaverickAIStrategy::xferPlayerState( Xfer *xfer, XferVersion version )
{
	if( version >= 2 )
	{
		xfer->xferInt( &m_scoutTimer );
		xfer->xferUnsignedInt( &m_startIntelFrame );
		xfer->xferInt( &m_expansionTimer );
		xfer->xferObjectID( &m_capturerID );
		xfer->xferObjectID( &m_hijackerID );
		xfer->xferInt( &m_tacticsTimer );
		xfer->xferInt( &m_retreatTimer );
		xfer->xferInt( &m_captureTimer );
		xfer->xferInt( &m_hijackTimer );
		for( Int s = 0; s < MAX_AI_SCOUTS; ++s )
		{
			xfer->xferObjectID( &m_scoutID[s] );
			xfer->xferInt( &m_scoutTargetFor[s] );
		}
		for( Int p = 0; p < MAX_PLAYER_COUNT; ++p )
		{
			xfer->xferUnsignedInt( &m_scoutSeenFrame[p] );
			xfer->xferBool( &m_startChecked[p] );
			xfer->xferBool( &m_startOccupied[p] );
			xfer->xferInt( &m_playerStartNdx[p] );
		}
		m_influence.xfer( xfer );
	}
	if( version >= 3 )
	{
		xfer->xferCoord3D( &m_maverickLastEnemyPos );
		xfer->xferUnsignedInt( &m_maverickLastEnemyFrame );
		xfer->xferUnsignedInt( &m_maverickLastRushFrame );
	}
	// GeneralsX @bugfix fbraz3 19/12/2026 Persist General's Challenge offensive grace deadline (V5)
	if( version >= 5 )
	{
		xfer->xferUnsignedInt( &m_challengeOffenseReadyFrame );
	}
	else if( xfer->getXferMode() == XFER_LOAD )
	{
		// Sentinel resolved to opponent-aware graceFrames on first onUpdate()
		m_challengeOffenseReadyFrame = 1;
	}
}

void MaverickAIStrategy::xferSkirmishState( Xfer *xfer, XferVersion version )
{
	if( version >= 2 )
	{
		xfer->xferUnsignedInt( &m_hopelessSinceFrame );
		xfer->xferUnsignedInt( &m_surrenderFrame );
	}
}

static Bool maverickStartPositionLoc( Int startNdx, Coord3D *pos )
{
	if( startNdx < 0 || startNdx >= MAX_PLAYER_COUNT || TheTerrainLogic == nullptr )
		return FALSE;

	AsciiString name;
	name.format( "Player_%d_Start", startNdx + 1 );
	Waypoint *way = TheTerrainLogic->getWaypointByName( name );
	if( way == nullptr )
		return FALSE;

	*pos = *way->getLocation();
	return TRUE;
}

Object *MaverickAIStrategy::findMaverickUnitFactory( AIPlayer &aiPlayer, const ThingTemplate *thing )
{
	if( thing == nullptr )
		return nullptr;

	Object *busyFactory = nullptr;
	for( BuildListInfo *info = aiPlayer.m_player->getBuildList(); info; info = info->getNext() )
	{
		Object *factory = TheGameLogic->findObjectByID( info->getObjectID() );
		if( factory == nullptr )
			continue;
		if( factory->getControllingPlayer() != aiPlayer.m_player )
		{
			info->setObjectID( INVALID_ID );
			continue;
		}
		if( factory->testStatus( OBJECT_STATUS_UNDER_CONSTRUCTION ) || factory->testStatus( OBJECT_STATUS_SOLD ) )
			continue;
		ProductionUpdateInterface *pu = factory->getProductionUpdateInterface();
		if( !pu || TheBuildAssistant->isPossibleToMakeUnit( factory, thing ) == FALSE )
			continue;
		if( pu->canQueueCreateUnit( thing ) != CANMAKE_OK )
			continue;

		// Avoid queuing behind an active order for the same factory and template so
		// completion matching by (factory, template) cannot steal a scripted team's unit.
		Bool hasConcurrentOrder = FALSE;
		for( DLINK_ITERATOR<TeamInQueue> iter = aiPlayer.iterate_TeamBuildQueue(); !iter.done(); iter.advance() )
		{
			TeamInQueue *team = iter.cur();
			if( team == nullptr )
				continue;
			for( WorkOrder *order = team->m_workOrders; order; order = order->m_next )
			{
				if( order->m_factoryID == factory->getID() &&
					order->m_numCompleted < order->m_numRequired &&
					order->m_thing && thing->isEquivalentTo( order->m_thing ) )
				{
					hasConcurrentOrder = TRUE;
					break;
				}
			}
			if( hasConcurrentOrder )
				break;
		}
		if( hasConcurrentOrder )
			continue;

		if( pu->getProductionCount() == 0 )
			return factory;
		if( busyFactory == nullptr )
			busyFactory = factory;
	}
	return busyFactory;
}

Bool MaverickAIStrategy::queueMaverickDefaultTeamUnit( AIPlayer &aiPlayer, const ThingTemplate *tmpl )
{
	Object *factory = findMaverickUnitFactory( aiPlayer, tmpl );
	if( factory == nullptr )
		return FALSE;

	ProductionUpdateInterface *pu = factory->getProductionUpdateInterface();
	if( pu == nullptr || !pu->queueCreateUnit( tmpl, pu->requestUniqueUnitID() ) )
		return FALSE;

	WorkOrder *order = newInstance(WorkOrder);
	order->m_thing = tmpl;
	order->m_factoryID = factory->getID();
	order->m_numRequired = 1;
	order->m_required = true;
	order->m_isResourceGatherer = FALSE;
	order->m_isScout = TRUE;
	order->m_next = nullptr;

	TeamInQueue *team = newInstance(TeamInQueue);
	aiPlayer.prependTo_TeamBuildQueue( team );
	team->m_priorityBuild = true;
	team->m_workOrders = order;
	team->m_frameStarted = TheGameLogic->getFrame();
	team->m_team = aiPlayer.m_player->getDefaultTeam();
	aiPlayer.m_teamDelay = 0;
	return TRUE;
}

const ThingTemplate *MaverickAIStrategy::cheapestScoutTemplate( AIPlayer &aiPlayer )
{
	const ThingTemplate *best = nullptr;
	Int bestCost = 0;

	for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
	{
		if( !t->isKindOf( KINDOF_INFANTRY ) && !t->isKindOf( KINDOF_VEHICLE ) )
			continue;
		if( t->isKindOf( KINDOF_DOZER ) || t->isKindOf( KINDOF_HARVESTER ) )
			continue;
		if( t->isKindOf( KINDOF_AIRCRAFT ) || t->isKindOf( KINDOF_IMMOBILE ) )
			continue;
		if( !aiPlayer.m_player->canBuild( t ) )
			continue;

		const Int cost = t->calcCostToBuild( aiPlayer.m_player );
		if( cost <= 0 || (best != nullptr && cost >= bestCost) )
			continue;
		if( findMaverickUnitFactory( aiPlayer, t ) == nullptr )
			continue;
		best = t;
		bestCost = cost;
	}
	return best;
}

Bool MaverickAIStrategy::scoutInQueue( AIPlayer &aiPlayer )
{
	DLINK_ITERATOR<TeamInQueue> iter = aiPlayer.iterate_TeamBuildQueue();
	while( !iter.done() )
	{
		TeamInQueue *team = iter.cur();
		iter.advance();
		if( team == nullptr )
			continue;
		Bool hasScoutOrder = FALSE;
		Bool stillQueued = FALSE;
		for( WorkOrder *order = team->m_workOrders; order; order = order->m_next )
		{
			if( !order->m_isScout )
				continue;
			hasScoutOrder = TRUE;
			Object *factory = TheGameLogic->findObjectByID( order->m_factoryID );
			ProductionUpdateInterface *pu = (factory && !factory->isEffectivelyDead() && factory->getControllingPlayer() == aiPlayer.m_player)
				? factory->getProductionUpdateInterface() : nullptr;
			if( pu && order->m_thing && pu->countUnitTypeInQueue( order->m_thing ) > 0 )
			{
				stillQueued = TRUE;
				break;
			}
		}
		if( hasScoutOrder )
		{
			if( stillQueued )
				return true;
			aiPlayer.removeFrom_TeamBuildQueue( team );
			deleteInstance( team );
		}
	}
	return false;
}

Object *MaverickAIStrategy::findScout( AIPlayer &aiPlayer )
{
	Team *team = aiPlayer.m_player->getDefaultTeam();
	if( team == nullptr )
		return nullptr;

	for( DLINK_ITERATOR<Object> iter = team->iterate_TeamMemberList(); !iter.done(); iter.advance() )
	{
		Object *obj = iter.cur();
		if( obj == nullptr || obj->isEffectivelyDead() )
			continue;
		if( !obj->isKindOf( KINDOF_INFANTRY ) && !obj->isKindOf( KINDOF_VEHICLE ) )
			continue;
		if( obj->isKindOf( KINDOF_PROJECTILE ) || obj->isKindOf( KINDOF_IMMOBILE ) )
			continue;
		if( obj->isKindOf( KINDOF_DOZER ) || obj->isKindOf( KINDOF_HARVESTER ) || obj->isKindOf( KINDOF_AIRCRAFT ) )
			continue;
		if( obj->getAI() == nullptr )
			continue;
		if( maverickIsSleepingUnit( obj ) )
			continue;

		Bool alreadyScouting = FALSE;
		for( Int slot = 0; slot < MAX_AI_SCOUTS; ++slot )
			if( m_scoutID[ slot ] == obj->getID() )
				alreadyScouting = TRUE;
		if( alreadyScouting )
			continue;

		return obj;
	}
	return nullptr;
}

void MaverickAIStrategy::queueScout( AIPlayer &aiPlayer )
{
	if( scoutInQueue( aiPlayer ) )
		return;

	Bool canBuildUnits = aiPlayer.m_player->getCanBuildUnits();
	aiPlayer.m_player->setCanBuildUnits( true );
	const ThingTemplate *tTemplate = cheapestScoutTemplate( aiPlayer );
	if( tTemplate != nullptr && aiPlayer.m_player->getMoney()->countMoney() >= 2 * (UnsignedInt)tTemplate->calcCostToBuild( aiPlayer.m_player ) )
	{
		queueMaverickDefaultTeamUnit( aiPlayer, tTemplate );
	}

	aiPlayer.m_player->setCanBuildUnits( canBuildUnits );
}

void MaverickAIStrategy::countStartIntel( const AIPlayer &aiPlayer, Int *enemies, Int *occupied, Int *unchecked ) const
{
	*enemies = *occupied = *unchecked = 0;
	if( ThePlayerList == nullptr )
		return;

	const Int playerCount = ThePlayerList->getPlayerCount();
	for( Int i = 0; i < playerCount && i < MAX_PLAYER_COUNT; ++i )
	{
		Player *p = ThePlayerList->getNthPlayer( i );
		if( p == nullptr || p == aiPlayer.m_player || !p->isPlayerActive() )
			continue;
		if( aiPlayer.m_player->getRelationship( p->getDefaultTeam() ) == ENEMIES )
			++(*enemies);
	}

	for( Int startNdx = 0; startNdx < MAX_PLAYER_COUNT; ++startNdx )
	{
		Coord3D there;
		if( !maverickStartPositionLoc( startNdx, &there ) )
			continue;
		if( m_startOccupied[ startNdx ] )
			++(*occupied);
		else if( !m_startChecked[ startNdx ] )
			++(*unchecked);
	}
}

void MaverickAIStrategy::updateStartIntel( AIPlayer &aiPlayer )
{
	const UnsignedInt now = TheGameLogic->getFrame();
	if( m_startIntelFrame != 0 && now < m_startIntelFrame + LOGICFRAMES_PER_SECOND )
		return;
	m_startIntelFrame = now;

	if( ThePlayerList == nullptr )
		return;

	const Int playerCount = ThePlayerList->getPlayerCount();

	for( Int i = 0; i < playerCount && i < MAX_PLAYER_COUNT; ++i )
	{
		Player *p = ThePlayerList->getNthPlayer( i );
		if( p == nullptr || m_playerStartNdx[ i ] >= 0 )
			continue;
		if( p != aiPlayer.m_player && aiPlayer.m_player->getRelationship( p->getDefaultTeam() ) != ALLIES )
			continue;

		const Int startNdx = p->getMpStartIndex();
		if( startNdx >= 0 && startNdx < MAX_PLAYER_COUNT )
		{
			m_playerStartNdx[ i ] = startNdx;
			m_startChecked[ startNdx ] = TRUE;
		}
	}

	for( Int slot = 0; slot < MAX_AI_SCOUTS; ++slot )
	{
		Object *scout = TheGameLogic->findObjectByID( m_scoutID[ slot ] );
		if( scout == nullptr || scout->isEffectivelyDead() || scout->getControllingPlayer() != aiPlayer.m_player )
			continue;

		const Coord3D *at = scout->getPosition();
		Real see = scout->getVisionRange();
		if( see < 1.0f )
			see = 1.0f;

		for( Int startNdx = 0; startNdx < MAX_PLAYER_COUNT; ++startNdx )
		{
			Bool pinned = FALSE;
			for( Int i = 0; i < MAX_PLAYER_COUNT; ++i )
				if( m_playerStartNdx[ i ] == startNdx )
					pinned = TRUE;
			if( m_startChecked[ startNdx ] && (pinned || !m_startOccupied[ startNdx ]) )
				continue;

			Coord3D there;
			if( !maverickStartPositionLoc( startNdx, &there ) )
				continue;

			const Real dx = there.x - at->x;
			const Real dy = there.y - at->y;
			if( dx*dx + dy*dy > see*see )
				continue;

			m_startChecked[ startNdx ] = TRUE;
			m_scoutSeenFrame[ startNdx ] = now;

			for( Int i = 0; i < playerCount && i < MAX_PLAYER_COUNT; ++i )
			{
				Player *p = ThePlayerList->getNthPlayer( i );
				if( p == nullptr || p == aiPlayer.m_player || p->getMpStartIndex() != startNdx )
					continue;
				if( aiPlayer.m_player->getRelationship( p->getDefaultTeam() ) != ENEMIES )
					continue;

				m_startOccupied[ startNdx ] = TRUE;
				m_playerStartNdx[ i ] = startNdx;
			}
		}
	}

	Int enemies = 0, occupied = 0, unchecked = 0;
	countStartIntel( aiPlayer, &enemies, &occupied, &unchecked );
	if( aiStartOccupiedOdds( enemies - occupied, unchecked ) < 1.0f )
		return;

	for( Int startNdx = 0; startNdx < MAX_PLAYER_COUNT; ++startNdx )
	{
		Coord3D there;
		if( m_startChecked[ startNdx ] || !maverickStartPositionLoc( startNdx, &there ) )
			continue;
		m_startChecked[ startNdx ] = TRUE;
		m_startOccupied[ startNdx ] = TRUE;
	}
}

Bool MaverickAIStrategy::nextScoutTarget( AIPlayer &aiPlayer, Int slot, const Coord3D *from, Coord3D *pos )
{
	if( slot < 0 || slot >= MAX_AI_SCOUTS || from == nullptr )
		return FALSE;

	const UnsignedInt now = TheGameLogic->getFrame();

	const UnsignedInt fresh = 25 * LOGICFRAMES_PER_SECOND;
	Int bestNdx = -1;
	Real bestScore = 0.0f;
	Bool bestSearching = FALSE;
	Coord3D bestPos;

	for( Int startNdx = 0; startNdx < MAX_PLAYER_COUNT; ++startNdx )
	{
		Coord3D there;
		if( !maverickStartPositionLoc( startNdx, &there ) )
			continue;

		const Bool searching = !m_startChecked[ startNdx ];
		if( !searching && !m_startOccupied[ startNdx ] )
			continue;

		Bool taken = FALSE;
		for( Int other = 0; other < MAX_AI_SCOUTS; ++other )
			if( other != slot && m_scoutID[ other ] != INVALID_ID && m_scoutTargetFor[ other ] == startNdx )
				taken = TRUE;
		if( taken )
			continue;

		const Real dx = there.x - from->x;
		const Real dy = there.y - from->y;
		const Real dist = WWMath::Sqrtf( dx*dx + dy*dy );

		const Real score = aiScoutScore( now, m_scoutSeenFrame[ startNdx ], dist, fresh );
		if( score <= 0.0f )
			continue;

		if( bestNdx < 0 || (searching && !bestSearching) ||
				(searching == bestSearching && score > bestScore) )
		{
			bestNdx = startNdx;
			bestScore = score;
			bestSearching = searching;
			bestPos = there;
		}
	}

	if( bestNdx < 0 )
		return FALSE;

	m_scoutTargetFor[ slot ] = bestNdx;
	*pos = bestPos;
	return TRUE;
}

void MaverickAIStrategy::doScouting( AIPlayer &aiPlayer )
{
	if( aiPlayer.m_player == nullptr || !aiPlayer.m_player->isPlayableSide() )
		return;

	updateStartIntel( aiPlayer );

	if( --m_scoutTimer > 0 )
		return;
	m_scoutTimer = 2 * LOGICFRAMES_PER_SECOND;

	const UnsignedInt now = TheGameLogic->getFrame();
	const Int me = aiPlayer.m_player->getPlayerIndex();

	// GeneralsX @feature fbraz3 01/12/2026 Remember last seen enemy position across Fog of War & trigger ready recon powers
	const Bool hasFoggedSighting = (m_maverickLastEnemyFrame > 0) &&
		(now - m_maverickLastEnemyFrame) <= (UnsignedInt)(90 * LOGICFRAMES_PER_SECOND) &&
		ThePartitionManager->getShroudStatusForPlayer( me, &m_maverickLastEnemyPos ) != CELLSHROUD_CLEAR;
	if( !hasFoggedSighting )
	{
		for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
		{
			if( obj->isEffectivelyDead() || obj->isKindOf( KINDOF_PROJECTILE ) )
				continue;
			if( aiPlayer.m_player->getRelationship( obj->getTeam() ) == ENEMIES &&
				obj->getShroudedStatus( me ) <= OBJECTSHROUD_PARTIAL_CLEAR && maverickKnowsAbout( obj, me ) )
			{
				if( obj->isKindOf( KINDOF_STRUCTURE ) || obj->isKindOf( KINDOF_CAN_ATTACK ) )
				{
					m_maverickLastEnemyPos = *obj->getPosition();
					m_maverickLastEnemyFrame = now;
					if( obj->isKindOf( KINDOF_CAN_ATTACK ) )
						break;
				}
			}
		}
	}

	// Fire ready map-reveal powers (Spy Satellite, Spy Drone, Radar Van Scan) on fogged threats or unsearched starts
	static const SpecialPowerType kReconPowers[] = { SPECIAL_SPY_SATELLITE, SPECIAL_SPY_DRONE, SPECIAL_RADAR_VAN_SCAN };
	for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
	{
		if( obj->isEffectivelyDead() || obj->getControllingPlayer() != aiPlayer.m_player )
			continue;
		for( Int p = 0; p < 3; ++p )
		{
			SpecialPowerModuleInterface *mod = obj->findSpecialPowerModuleInterface( kReconPowers[p] );
			if( mod == nullptr || !mod->isReady() )
				continue;

			Coord3D reconTarget;
			Bool hasReconTarget = FALSE;
			if( m_maverickLastEnemyFrame > 0 && (now - m_maverickLastEnemyFrame) <= (UnsignedInt)(90 * LOGICFRAMES_PER_SECOND) &&
				ThePartitionManager->getShroudStatusForPlayer( me, &m_maverickLastEnemyPos ) != CELLSHROUD_CLEAR )
			{
				reconTarget = m_maverickLastEnemyPos;
				hasReconTarget = TRUE;
			}
			else
			{
				UnsignedInt oldestSeen = now;
				for( Int startNdx = 0; startNdx < MAX_PLAYER_COUNT; ++startNdx )
				{
					Coord3D there;
					if( !maverickStartPositionLoc( startNdx, &there ) )
						continue;
					if( !m_startChecked[startNdx] || m_startOccupied[startNdx] )
					{
						if( ThePartitionManager->getShroudStatusForPlayer( me, &there ) != CELLSHROUD_CLEAR &&
							(!hasReconTarget || m_scoutSeenFrame[startNdx] < oldestSeen) )
						{
							oldestSeen = m_scoutSeenFrame[startNdx];
							reconTarget = there;
							hasReconTarget = TRUE;
						}
					}
				}
			}
			if( !hasReconTarget )
			{
				for( Object *sup = TheGameLogic->getFirstObject(); sup; sup = sup->getNextObject() )
				{
					if( sup->isEffectivelyDead() )
						continue;
					if( sup->isKindOf( KINDOF_SUPPLY_SOURCE ) &&
						ThePartitionManager->getShroudStatusForPlayer( me, sup->getPosition() ) != CELLSHROUD_CLEAR )
					{
						reconTarget = *sup->getPosition();
						hasReconTarget = TRUE;
						break;
					}
				}
			}
			if( hasReconTarget )
			{
				mod->doSpecialPowerAtLocation( &reconTarget, 0.0f, CMD_FROM_AI );
			}
		}
	}

	Bool ordered = FALSE;
	Bool needScout = FALSE;

	for( Int slot = 0; slot < MAX_AI_SCOUTS; ++slot )
	{
		Object *scout = TheGameLogic->findObjectByID( m_scoutID[ slot ] );
		if( scout && (scout->isEffectivelyDead() || scout->getControllingPlayer() != aiPlayer.m_player) )
			scout = nullptr;

		if( scout == nullptr )
		{
			m_scoutID[ slot ] = INVALID_ID;
			scout = findScout( aiPlayer );
			if( scout )
				m_scoutID[ slot ] = scout->getID();
		}

		if( scout == nullptr )
		{
			needScout = TRUE;
			continue;
		}

		AIUpdateInterface *ai = scout->getAI();
		if( ai == nullptr || !ai->isIdle() )
			continue;

		Coord3D goal;
		if( nextScoutTarget( aiPlayer, slot, scout->getPosition(), &goal ) )
		{
			ai->aiMoveToPosition( &goal, CMD_FROM_AI );
			ordered = TRUE;
		}
		else
		{
			// Explore shrouded supply expansions or neutral tech buildings once start positions are checked
			Object *bestExplore = nullptr;
			Real bestDistSqr = 0.0f;
			const Coord3D *sPos = scout->getPosition();
			for( Object *sup = TheGameLogic->getFirstObject(); sup; sup = sup->getNextObject() )
			{
				if( sup->isEffectivelyDead() )
					continue;
				if( !sup->isKindOf( KINDOF_SUPPLY_SOURCE ) && !sup->isKindOf( KINDOF_TECH_BUILDING ) )
					continue;
				if( ThePartitionManager->getShroudStatusForPlayer( me, sup->getPosition() ) != CELLSHROUD_SHROUDED )
					continue;
				const Real d = sqr( sup->getPosition()->x - sPos->x ) + sqr( sup->getPosition()->y - sPos->y );
				if( bestExplore == nullptr || d < bestDistSqr )
				{
					bestExplore = sup;
					bestDistSqr = d;
				}
			}
			if( bestExplore != nullptr )
			{
				goal = *bestExplore->getPosition();
				ai->aiMoveToPosition( &goal, CMD_FROM_AI );
				ordered = TRUE;
			}
		}
	}

	if( needScout )
		queueScout( aiPlayer );

	if( ordered )
		m_scoutTimer = 12 * LOGICFRAMES_PER_SECOND;
}

// GeneralsX @feature fbraz3 01/12/2026 Mod-safe healing and propaganda support helpers for Maverick AI
static Bool maverickHasPropagandaBehavior( const Object *obj )
{
	if( obj == nullptr )
		return FALSE;
	if( obj->isDisabled() )
	{
		DisabledMaskType allButHeld = MAKE_DISABLED_MASK( DISABLED_HELD );
		FLIP_DISABLEDMASK( allButHeld );
		if( TEST_DISABLEDMASK_ANY( obj->getDisabledFlags(), allButHeld ) )
			return FALSE;
	}
	static const NameKeyType key_PropagandaTowerBehavior = NAMEKEY( "PropagandaTowerBehavior" );
	return obj->findUpdateModule( key_PropagandaTowerBehavior ) != nullptr;
}

static Bool maverickIsMobileHealer( const Object *obj )
{
	if( obj == nullptr || obj->isKindOf( KINDOF_STRUCTURE ) || obj->isKindOf( KINDOF_CAN_ATTACK ) )
		return FALSE;
	static const NameKeyType key_AutoHealBehavior = NAMEKEY( "AutoHealBehavior" );
	const AutoHealBehavior *ahb = (const AutoHealBehavior *)obj->findUpdateModule( key_AutoHealBehavior );
	if( ahb == nullptr || !ahb->isHealActive() )
		return FALSE;
	const AutoHealBehaviorModuleData *d = ahb->getHealModuleData();
	return d != nullptr && d->m_radius > 0.0f;
}

static Bool maverickCanAutoHealUnit( const Object *healer, const Object *unit )
{
	if( healer == nullptr || unit == nullptr )
		return FALSE;
	static const NameKeyType key_AutoHealBehavior = NAMEKEY( "AutoHealBehavior" );
	const AutoHealBehavior *ahb = (const AutoHealBehavior *)healer->findUpdateModule( key_AutoHealBehavior );
	if( ahb == nullptr || !ahb->isHealActive() )
		return FALSE;
	const AutoHealBehaviorModuleData *d = ahb->getHealModuleData();
	if( d == nullptr || d->m_radius <= 0.0f )
		return FALSE;
#if RTS_ZEROHOUR
	if( d->m_skipSelfForHealing && healer == unit )
		return FALSE;
	return unit->isAnyKindOf( d->m_kindOf ) && !unit->isAnyKindOf( d->m_forbiddenKindOf );
#else
	return unit->isAnyKindOf( d->m_kindOf );
#endif
}

static Bool maverickTemplateHasPropagandaBehavior( const ThingTemplate *tmpl )
{
	return maverickTemplateHasModule( tmpl, "PropagandaTowerBehavior" );
}

static Bool maverickIsSafeHub( const Object *hub, const AIInfluenceMap &influence )
{
	if( hub == nullptr || hub->isEffectivelyDead() )
		return FALSE;
	if( hub->testStatus( OBJECT_STATUS_UNDER_CONSTRUCTION ) || hub->testStatus( OBJECT_STATUS_SOLD ) )
		return FALSE;
	const Coord3D *pos = hub->getPosition();
	return influence.enemyAt( pos->x, pos->y ) <= influence.friendAt( pos->x, pos->y );
}

void MaverickAIStrategy::doAdaptiveEconomy( AIPlayer &aiPlayer )
{
	if( aiPlayer.m_player == nullptr || !aiPlayer.m_player->isPlayableSide() )
		return;

	if( --m_expansionTimer > 0 )
		return;
	m_expansionTimer = 15 * LOGICFRAMES_PER_SECOND;

	if( !m_influence.isBuilt() )
		rebuildInfluence( aiPlayer );

	// GeneralsX @feature fbraz3 01/12/2026 Actively build China Speaker/Propaganda Towers near production/choke hubs
	if( aiPlayer.m_baseCenterSet && aiPlayer.m_player->getMoney()->countMoney() >= 800 )
	{
		const ThingTemplate *speakerTmpl = nullptr;
		for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
		{
			if( !t->isKindOf( KINDOF_STRUCTURE ) || !aiPlayer.m_player->canBuild( t ) )
				continue;
			if( maverickTemplateHasPropagandaBehavior( t ) )
			{
				speakerTmpl = t;
				break;
			}
		}

		if( speakerTmpl != nullptr )
		{
			Int speakerCount = 0;
			for( BuildListInfo *info = aiPlayer.m_player->getBuildList(); info; info = info->getNext() )
			{
				if( info->getTemplateName() == speakerTmpl->getName() )
				{
					Object *existing = TheGameLogic->findObjectByID( info->getObjectID() );
					if( existing != nullptr || (info->getObjectID() == INVALID_ID && info->isBuildable()) )
						++speakerCount;
				}
			}

			const Int targetSpeakers = (aiPlayer.m_player->getMoney()->countMoney() >= 1600) ? 2 : 1;
			if( speakerCount < targetSpeakers )
			{
				Coord3D anchor = aiPlayer.m_baseCenter;
				for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
				{
					if( obj->isEffectivelyDead() || obj->getControllingPlayer() != aiPlayer.m_player )
						continue;
					if( obj->isKindOf( KINDOF_FS_WARFACTORY ) && !obj->testStatus( OBJECT_STATUS_UNDER_CONSTRUCTION ) )
					{
						anchor = *obj->getPosition();
						break;
					}
				}

				const Real angle = speakerTmpl->getPlacementViewAngle();
				static const Real offsets[4][2] = { { 130.0f, 0.0f }, { -130.0f, 0.0f }, { 0.0f, 130.0f }, { 0.0f, -130.0f } };
				Coord3D buildPos = anchor;
				Bool foundLegal = FALSE;
				for( Int ring = 0; ring < 2 && !foundLegal; ++ring )
				{
					const Real scale = (ring == 0) ? 1.0f : 1.6f;
					for( Int dir = 0; dir < 4; ++dir )
					{
						Coord3D candidate = anchor;
						candidate.x += offsets[dir][0] * scale;
						candidate.y += offsets[dir][1] * scale;
						candidate.z = TheTerrainLogic->getGroundHeight( candidate.x, candidate.y );
						if( TheBuildAssistant->isLocationLegalToBuild( &candidate, speakerTmpl, angle,
								BuildAssistant::CLEAR_PATH | BuildAssistant::TERRAIN_RESTRICTIONS | BuildAssistant::NO_OBJECT_OVERLAP,
								nullptr, aiPlayer.m_player ) == LBC_OK )
						{
							buildPos = candidate;
							foundLegal = TRUE;
							break;
						}
					}
				}
				TheTerrainVisual->removeAllBibs();
				if( foundLegal )
				{
					buildPos.z = 0;
					aiPlayer.m_player->addToPriorityBuildList( speakerTmpl->getName(), &buildPos, angle );
				}
			}
		}
	}

	// GeneralsX @feature fbraz3 01/12/2026 Rebuild destroyed Command Center anywhere safe, or build a 2nd CC when wealthy
	Bool savingForCC = FALSE;
	{
		const ThingTemplate *ccTmpl = nullptr;
		for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
		{
			if( t->isKindOf( KINDOF_STRUCTURE ) && t->isKindOf( KINDOF_COMMANDCENTER ) && aiPlayer.m_player->canBuild( t ) )
			{
				ccTmpl = t;
				break;
			}
		}

		if( ccTmpl != nullptr )
		{
			Int ccCount = 0;
			Int myCombatGround = 0;
			Coord3D firstCCPos = aiPlayer.m_baseCenter;
			Coord3D safeHubPos = aiPlayer.m_baseCenter;
			Int safeHubPriority = 0;
			Bool hasOldBaseStructure = FALSE;

			for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
			{
				if( obj->isEffectivelyDead() || obj->getControllingPlayer() != aiPlayer.m_player )
					continue;
				if( obj->isKindOf( KINDOF_COMMANDCENTER ) && !obj->testStatus( OBJECT_STATUS_SOLD ) )
				{
					if( ccCount == 0 )
						firstCCPos = *obj->getPosition();
					++ccCount;
				}
				if( obj->isKindOf( KINDOF_VEHICLE ) && obj->isKindOf( KINDOF_CAN_ATTACK ) &&
					!obj->isKindOf( KINDOF_AIRCRAFT ) && !obj->isKindOf( KINDOF_DOZER ) && !obj->isKindOf( KINDOF_HARVESTER ) )
				{
					++myCombatGround;
				}
				if( obj->isKindOf( KINDOF_STRUCTURE ) && !obj->testStatus( OBJECT_STATUS_SOLD ) )
				{
					if( sqr( obj->getPosition()->x - aiPlayer.m_baseCenter.x ) + sqr( obj->getPosition()->y - aiPlayer.m_baseCenter.y ) <= sqr( aiPlayer.m_baseRadius ) )
						hasOldBaseStructure = TRUE;
					if( maverickIsSafeHub( obj, m_influence ) )
					{
						Int prio = 1;
						if( obj->isKindOf( KINDOF_CASH_GENERATOR ) )
							prio = 2;
						if( obj->isKindOf( KINDOF_FS_WARFACTORY ) )
							prio = 3;
						if( prio > safeHubPriority )
						{
							safeHubPriority = prio;
							safeHubPos = *obj->getPosition();
						}
					}
				}
			}

			for( BuildListInfo *info = aiPlayer.m_player->getBuildList(); info; info = info->getNext() )
			{
				if( info->getTemplateName() == ccTmpl->getName() && info->getObjectID() == INVALID_ID && info->isBuildable() )
					++ccCount;
			}

			const UnsignedInt cash = aiPlayer.m_player->getMoney()->countMoney();
			const Bool needRebuildCC = (ccCount == 0);
			const Bool wantSecondCC = (ccCount == 1 && cash >= 6000 && myCombatGround >= 6);
			if( needRebuildCC && cash < (UnsignedInt)ccTmpl->calcCostToBuild( aiPlayer.m_player ) + 500 )
				savingForCC = TRUE;

			Object *dozer = (needRebuildCC || wantSecondCC) ? aiPlayer.findDozer( &aiPlayer.m_baseCenter ) : nullptr;
			if( (needRebuildCC || wantSecondCC) && dozer != nullptr && TheBuildAssistant->canMakeUnit( dozer, ccTmpl ) == CANMAKE_OK )
			{
				Coord3D anchor = aiPlayer.m_baseCenter;
				if( needRebuildCC )
				{
					if( safeHubPriority > 0 )
						anchor = safeHubPos;
					else if( maverickIsSafeHub( dozer, m_influence ) )
						anchor = *dozer->getPosition();
				}
				else
				{
					for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
					{
						if( obj->isEffectivelyDead() || obj->getControllingPlayer() != aiPlayer.m_player )
							continue;
						if( obj->isKindOf( KINDOF_CASH_GENERATOR ) && maverickIsSafeHub( obj, m_influence ) )
						{
							if( sqr( obj->getPosition()->x - firstCCPos.x ) + sqr( obj->getPosition()->y - firstCCPos.y ) >= sqr( 350.0f ) )
							{
								anchor = *obj->getPosition();
								break;
							}
						}
					}
				}

				static const Real kDirs[8][2] = {
					{  1.0f,  0.0f }, { -1.0f,  0.0f }, {  0.0f,  1.0f }, {  0.0f, -1.0f },
					{  0.70710678f,  0.70710678f }, { -0.70710678f,  0.70710678f },
					{  0.70710678f, -0.70710678f }, { -0.70710678f, -0.70710678f }
				};
				static const Real kRebuildRings[4] = { 0.0f, 180.0f, 320.0f, 480.0f };
				static const Real kSecondRings[3] = { 260.0f, 400.0f, 540.0f };
				const Real *rings = needRebuildCC ? kRebuildRings : kSecondRings;
				const Int numRings = needRebuildCC ? 4 : 3;
				const Real angle = ccTmpl->getPlacementViewAngle();
				Coord3D buildPos = anchor;
				Bool foundLegal = FALSE;

				for( Int r = 0; r < numRings && !foundLegal; ++r )
				{
					const Int dirCount = (rings[r] <= 1.0f) ? 1 : 8;
					for( Int d = 0; d < dirCount; ++d )
					{
						Coord3D cand = anchor;
						cand.x += kDirs[d][0] * rings[r];
						cand.y += kDirs[d][1] * rings[r];
						cand.z = TheTerrainLogic->getGroundHeight( cand.x, cand.y );
						if( wantSecondCC && (sqr( cand.x - firstCCPos.x ) + sqr( cand.y - firstCCPos.y ) < sqr( 350.0f )) )
							continue;
						if( m_influence.enemyAt( cand.x, cand.y ) > m_influence.friendAt( cand.x, cand.y ) )
							continue;
						if( !aiPlayer.isLocationSafe( &cand, ccTmpl ) )
							continue;
						if( TheBuildAssistant->isLocationLegalToBuild( &cand, ccTmpl, angle,
								BuildAssistant::CLEAR_PATH | BuildAssistant::TERRAIN_RESTRICTIONS | BuildAssistant::NO_OBJECT_OVERLAP,
								nullptr, aiPlayer.m_player ) == LBC_OK )
						{
							buildPos = cand;
							foundLegal = TRUE;
							break;
						}
					}
				}
				TheTerrainVisual->removeAllBibs();
				if( foundLegal )
				{
					buildPos.z = 0;
					aiPlayer.m_player->addToPriorityBuildList( ccTmpl->getName(), &buildPos, angle );
					if( needRebuildCC )
					{
						aiPlayer.m_readyToBuildStructure = true;
						aiPlayer.m_buildDelay = 0;
						if( !hasOldBaseStructure )
						{
							aiPlayer.m_baseCenter = buildPos;
							aiPlayer.m_baseCenterSet = TRUE;
						}
					}
				}
			}
		}
	}
	if( savingForCC )
		return;

	// GeneralsX @feature fbraz3 01/12/2026 Fortify unprotected Supply Centers / expansions with Tunnel Network or Base Defense
	if( aiPlayer.m_baseCenterSet && aiPlayer.m_player->getMoney()->countMoney() >= 1100 )
	{
		Object *unprotectedSupply = nullptr;
		for( Object *sup = TheGameLogic->getFirstObject(); sup; sup = sup->getNextObject() )
		{
			if( sup->isEffectivelyDead() || sup->getControllingPlayer() != aiPlayer.m_player )
				continue;
			if( !sup->isKindOf( KINDOF_CASH_GENERATOR ) || sup->testStatus( OBJECT_STATUS_UNDER_CONSTRUCTION ) || sup->testStatus( OBJECT_STATUS_SOLD ) )
				continue;

			Bool hasDefense = FALSE;
			const Coord3D *sPos = sup->getPosition();
			for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
			{
				if( obj->isEffectivelyDead() || obj->getControllingPlayer() != aiPlayer.m_player || !obj->isKindOf( KINDOF_STRUCTURE ) || obj->testStatus( OBJECT_STATUS_SOLD ) )
					continue;
				if( !obj->isKindOf( KINDOF_FS_BASE_DEFENSE ) && !(obj->getContain() != nullptr && obj->getContain()->isTunnelContain()) )
					continue;
				if( sqr( obj->getPosition()->x - sPos->x ) + sqr( obj->getPosition()->y - sPos->y ) <= sqr( 380.0f ) )
				{
					hasDefense = TRUE;
					break;
				}
			}
			if( !hasDefense )
			{
				for( BuildListInfo *info = aiPlayer.m_player->getBuildList(); info; info = info->getNext() )
				{
					if( info->getObjectID() != INVALID_ID || !info->isBuildable() )
						continue;
					const ThingTemplate *bt = TheThingFactory->findTemplate( info->getTemplateName() );
					if( bt == nullptr )
						continue;
					if( !bt->isKindOf( KINDOF_FS_BASE_DEFENSE ) && !maverickTemplateHasModule( bt, "TunnelContain" ) )
						continue;
					if( sqr( info->getLocation()->x - sPos->x ) + sqr( info->getLocation()->y - sPos->y ) <= sqr( 380.0f ) )
					{
						hasDefense = TRUE;
						break;
					}
				}
			}
			if( !hasDefense )
			{
				unprotectedSupply = sup;
				break;
			}
		}

		if( unprotectedSupply != nullptr )
		{
			const ThingTemplate *defTmpl = nullptr;
			Int defPrio = 0;
			for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
			{
				if( !t->isKindOf( KINDOF_STRUCTURE ) || !aiPlayer.m_player->canBuild( t ) )
					continue;
				if( t->isKindOf( KINDOF_FS_SUPERWEAPON ) || t->isKindOf( KINDOF_COMMANDCENTER ) )
					continue;
				Int prio = 0;
				if( maverickTemplateHasModule( t, "TunnelContain" ) )
					prio = 3;
				else if( t->isKindOf( KINDOF_FS_BASE_DEFENSE ) && t->isKindOf( KINDOF_CAN_ATTACK ) )
					prio = (maverickTemplateCanAttackAir( t ) || maverickTemplateHasContain( t )) ? 2 : 1;
				if( prio > defPrio )
				{
					defPrio = prio;
					defTmpl = t;
				}
			}

			Object *dozer = aiPlayer.findDozer( unprotectedSupply->getPosition() );
			if( defTmpl != nullptr && dozer != nullptr && TheBuildAssistant->canMakeUnit( dozer, defTmpl ) == CANMAKE_OK )
			{
				static const Real kDirs[8][2] = {
					{  1.0f,  0.0f }, { -1.0f,  0.0f }, {  0.0f,  1.0f }, {  0.0f, -1.0f },
					{  0.70710678f,  0.70710678f }, { -0.70710678f,  0.70710678f },
					{  0.70710678f, -0.70710678f }, { -0.70710678f, -0.70710678f }
				};
				static const Real kRings[2] = { 150.0f, 230.0f };
				const Real angle = defTmpl->getPlacementViewAngle();
				const Coord3D *anchor = unprotectedSupply->getPosition();
				Coord3D buildPos = *anchor;
				Bool foundLegal = FALSE;
				for( Int r = 0; r < 2 && !foundLegal; ++r )
				{
					for( Int d = 0; d < 8; ++d )
					{
						Coord3D cand = *anchor;
						cand.x += kDirs[d][0] * kRings[r];
						cand.y += kDirs[d][1] * kRings[r];
						cand.z = TheTerrainLogic->getGroundHeight( cand.x, cand.y );
						if( m_influence.enemyAt( cand.x, cand.y ) > m_influence.friendAt( cand.x, cand.y ) )
							continue;
						if( !aiPlayer.isLocationSafe( &cand, defTmpl ) )
							continue;
						if( TheBuildAssistant->isLocationLegalToBuild( &cand, defTmpl, angle,
								BuildAssistant::CLEAR_PATH | BuildAssistant::TERRAIN_RESTRICTIONS | BuildAssistant::NO_OBJECT_OVERLAP,
								nullptr, aiPlayer.m_player ) == LBC_OK )
						{
							buildPos = cand;
							foundLegal = TRUE;
							break;
						}
					}
				}
				TheTerrainVisual->removeAllBibs();
				if( foundLegal )
				{
					buildPos.z = 0;
					aiPlayer.m_player->addToPriorityBuildList( defTmpl->getName(), &buildPos, angle );
				}
			}
		}
	}

	// GeneralsX @feature fbraz3 02/12/2026 Build forward War Factory / Arms Dealer at safe distant expansions when wealthy
	if( aiPlayer.m_baseCenterSet && aiPlayer.m_player->getMoney()->countMoney() >= 3500 )
	{
		Object *forwardSupply = nullptr;
		for( Object *sup = TheGameLogic->getFirstObject(); sup; sup = sup->getNextObject() )
		{
			if( sup->isEffectivelyDead() || sup->getControllingPlayer() != aiPlayer.m_player )
				continue;
			if( !sup->isKindOf( KINDOF_CASH_GENERATOR ) || sup->testStatus( OBJECT_STATUS_UNDER_CONSTRUCTION ) || sup->testStatus( OBJECT_STATUS_SOLD ) )
				continue;
			if( !maverickIsSafeHub( sup, m_influence ) )
				continue;
			const Coord3D *sPos = sup->getPosition();
			if( sqr( sPos->x - aiPlayer.m_baseCenter.x ) + sqr( sPos->y - aiPlayer.m_baseCenter.y ) <= sqr( aiPlayer.m_baseRadius * 1.8f ) )
				continue;

			Bool hasWarFactory = FALSE;
			for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
			{
				if( obj->isEffectivelyDead() || obj->getControllingPlayer() != aiPlayer.m_player || !obj->isKindOf( KINDOF_FS_WARFACTORY ) || obj->testStatus( OBJECT_STATUS_SOLD ) )
					continue;
				if( sqr( obj->getPosition()->x - sPos->x ) + sqr( obj->getPosition()->y - sPos->y ) <= sqr( 650.0f ) )
				{
					hasWarFactory = TRUE;
					break;
				}
			}
			if( !hasWarFactory )
			{
				for( BuildListInfo *info = aiPlayer.m_player->getBuildList(); info; info = info->getNext() )
				{
					if( info->getObjectID() != INVALID_ID || !info->isBuildable() )
						continue;
					const ThingTemplate *bt = TheThingFactory->findTemplate( info->getTemplateName() );
					if( bt && bt->isKindOf( KINDOF_FS_WARFACTORY ) &&
						sqr( info->getLocation()->x - sPos->x ) + sqr( info->getLocation()->y - sPos->y ) <= sqr( 650.0f ) )
					{
						hasWarFactory = TRUE;
						break;
					}
				}
			}
			if( !hasWarFactory )
			{
				forwardSupply = sup;
				break;
			}
		}

		if( forwardSupply != nullptr )
		{
			const ThingTemplate *wfTmpl = nullptr;
			for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
			{
				if( t->isKindOf( KINDOF_STRUCTURE ) && t->isKindOf( KINDOF_FS_WARFACTORY ) && aiPlayer.m_player->canBuild( t ) )
				{
					wfTmpl = t;
					break;
				}
			}
			Object *dozer = aiPlayer.findDozer( forwardSupply->getPosition() );
			if( wfTmpl != nullptr && dozer != nullptr && TheBuildAssistant->canMakeUnit( dozer, wfTmpl ) == CANMAKE_OK )
			{
				static const Real kDirs[8][2] = {
					{  1.0f,  0.0f }, { -1.0f,  0.0f }, {  0.0f,  1.0f }, {  0.0f, -1.0f },
					{  0.70710678f,  0.70710678f }, { -0.70710678f,  0.70710678f },
					{  0.70710678f, -0.70710678f }, { -0.70710678f, -0.70710678f }
				};
				static const Real kRings[2] = { 200.0f, 320.0f };
				const Real angle = wfTmpl->getPlacementViewAngle();
				const Coord3D *anchor = forwardSupply->getPosition();
				Coord3D buildPos = *anchor;
				Bool foundLegal = FALSE;
				for( Int r = 0; r < 2 && !foundLegal; ++r )
				{
					for( Int d = 0; d < 8; ++d )
					{
						Coord3D cand = *anchor;
						cand.x += kDirs[d][0] * kRings[r];
						cand.y += kDirs[d][1] * kRings[r];
						cand.z = TheTerrainLogic->getGroundHeight( cand.x, cand.y );
						if( m_influence.enemyAt( cand.x, cand.y ) > m_influence.friendAt( cand.x, cand.y ) )
							continue;
						if( !aiPlayer.isLocationSafe( &cand, wfTmpl ) )
							continue;
						if( TheBuildAssistant->isLocationLegalToBuild( &cand, wfTmpl, angle,
								BuildAssistant::CLEAR_PATH | BuildAssistant::TERRAIN_RESTRICTIONS | BuildAssistant::NO_OBJECT_OVERLAP,
								nullptr, aiPlayer.m_player ) == LBC_OK )
						{
							buildPos = cand;
							foundLegal = TRUE;
							break;
						}
					}
				}
				TheTerrainVisual->removeAllBibs();
				if( foundLegal )
				{
					buildPos.z = 0;
					aiPlayer.m_player->addToPriorityBuildList( wfTmpl->getName(), &buildPos, angle );
				}
			}
		}
	}

	// GeneralsX @feature fbraz3 01/12/2026 Inject missing support/siege units (healer / detector / siege / transport passengers) and pro faction upgrades
	if( aiPlayer.m_player->getMoney()->countMoney() >= 900 && !scoutInQueue( aiPlayer ) )
	{
		Int myCombatGround = 0, myHealers = 0, myDetectors = 0, myLongRangeSiege = 0, enemyStealth = 0;
		Int myUnderfilledTransports = 0, myFreeInfantry = 0;
		const Int me = aiPlayer.m_player->getPlayerIndex();
		static const NameKeyType key_StealthDetectorUpdate = NAMEKEY( "StealthDetectorUpdate" );
		for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
		{
			if( obj->isEffectivelyDead() )
				continue;
			if( obj->getControllingPlayer() == aiPlayer.m_player )
			{
				if( maverickIsMobileHealer( obj ) )
					++myHealers;
				if( !obj->isKindOf( KINDOF_STRUCTURE ) && obj->findUpdateModule( key_StealthDetectorUpdate ) != nullptr )
					++myDetectors;
				if( obj->isKindOf( KINDOF_VEHICLE ) && obj->isKindOf( KINDOF_CAN_ATTACK ) && !obj->isKindOf( KINDOF_AIRCRAFT ) && !obj->isKindOf( KINDOF_DOZER ) && !obj->isKindOf( KINDOF_HARVESTER ) )
					++myCombatGround;
				if( !obj->isKindOf( KINDOF_STRUCTURE ) && !obj->isKindOf( KINDOF_AIRCRAFT ) && maverickTemplateMaxWeaponRange( obj->getTemplate() ) >= 300.0f )
					++myLongRangeSiege;
				const ContainModuleInterface *contain = obj->getContain();
				if( !obj->isKindOf( KINDOF_STRUCTURE ) && !obj->isKindOf( KINDOF_AIRCRAFT ) && contain != nullptr && contain->isPassengerAllowedToFire() &&
					contain->getContainMax() > 0 && contain->getContainCount() < (UnsignedInt)contain->getContainMax() )
					++myUnderfilledTransports;
				if( !obj->isContained() && obj->isKindOf( KINDOF_INFANTRY ) && obj->isKindOf( KINDOF_CAN_ATTACK ) && !obj->isKindOf( KINDOF_DOZER ) )
					++myFreeInfantry;
			}
			else if( aiPlayer.m_player->getRelationship( obj->getTeam() ) == ENEMIES && maverickKnowsAbout( obj, me ) )
			{
				if( obj->testStatus( OBJECT_STATUS_STEALTHED ) || obj->isKindOf( KINDOF_STEALTH_GARRISON ) )
					++enemyStealth;
			}
		}

		const ThingTemplate *supportTmpl = nullptr;
		if( myUnderfilledTransports > 0 && myFreeInfantry < 2 )
		{
			const ThingTemplate *fallbackInf = nullptr;
			for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
			{
				if( !t->isKindOf( KINDOF_INFANTRY ) || !t->isKindOf( KINDOF_CAN_ATTACK ) || t->isKindOf( KINDOF_DOZER ) || !aiPlayer.m_player->canBuild( t ) )
					continue;
				if( findMaverickUnitFactory( aiPlayer, t ) == nullptr )
					continue;
				if( maverickTemplatePreferredAgainst( t, KINDOF_VEHICLE ) )
				{
					supportTmpl = t;
					break;
				}
				if( fallbackInf == nullptr )
					fallbackInf = t;
			}
			if( supportTmpl == nullptr )
				supportTmpl = fallbackInf;
		}
		if( supportTmpl == nullptr && aiPlayer.m_player->getMoney()->countMoney() >= 1400 && myCombatGround >= 2 && myHealers == 0 )
		{
			for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
			{
				if( !t->isKindOf( KINDOF_VEHICLE ) || t->isKindOf( KINDOF_CAN_ATTACK ) || t->isKindOf( KINDOF_STRUCTURE ) || !aiPlayer.m_player->canBuild( t ) )
					continue;
				if( maverickTemplateHasModule( t, "AutoHealBehavior" ) && findMaverickUnitFactory( aiPlayer, t ) != nullptr )
				{
					supportTmpl = t;
					break;
				}
			}
		}
		if( supportTmpl == nullptr && aiPlayer.m_player->getMoney()->countMoney() >= 1400 && enemyStealth > 0 && myDetectors == 0 )
		{
			for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
			{
				if( t->isKindOf( KINDOF_STRUCTURE ) || t->isKindOf( KINDOF_AIRCRAFT ) || !aiPlayer.m_player->canBuild( t ) )
					continue;
				if( maverickTemplateHasModule( t, "StealthDetectorUpdate" ) && findMaverickUnitFactory( aiPlayer, t ) != nullptr )
				{
					supportTmpl = t;
					break;
				}
			}
		}
		if( supportTmpl == nullptr && aiPlayer.m_player->getMoney()->countMoney() >= 1400 && myCombatGround >= 4 && myLongRangeSiege < 2 )
		{
			for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
			{
				if( !t->isKindOf( KINDOF_VEHICLE ) || !t->isKindOf( KINDOF_CAN_ATTACK ) || t->isKindOf( KINDOF_AIRCRAFT ) || !aiPlayer.m_player->canBuild( t ) )
					continue;
				if( maverickTemplateMaxWeaponRange( t ) >= 300.0f && findMaverickUnitFactory( aiPlayer, t ) != nullptr )
				{
					supportTmpl = t;
					break;
				}
			}
		}
		if( supportTmpl != nullptr )
		{
			Bool canBuildUnits = aiPlayer.m_player->getCanBuildUnits();
			aiPlayer.m_player->setCanBuildUnits( true );
			queueMaverickDefaultTeamUnit( aiPlayer, supportTmpl );
			aiPlayer.m_player->setCanBuildUnits( canBuildUnits );
		}
	}

	if( TheUpgradeCenter != nullptr && aiPlayer.m_player->getMoney()->countMoney() >= 1000 )
	{
		static const char *const kProUpgrades[] = {
			"Upgrade_AmericaSupplyLines",
			"Upgrade_GLAWorkerShoes",
			"Upgrade_ChinaSubliminalMessaging",
			"Upgrade_GLAFortifiedStructure",
			"Upgrade_AmericaTOWMissile",
			"Upgrade_AmericaCountermeasures",
			"Upgrade_AmericaStealthComanche",
			"Upgrade_AirForceLaserMissiles",
			"Upgrade_GLABuggyAmmo",
			"Upgrade_GLAAPBullets",
			"Upgrade_GLAScorpionRocket",
			"Upgrade_GLAAnthraxGamma",
			"Upgrade_GLADemolitions",
			"Upgrade_ChinaBlackNapalm",
			"Upgrade_AmericaAdvancedTraining",
			"Upgrade_ChinaChainGuns",
			"Upgrade_ChinaUraniumShells",
			"Upgrade_ChinaNuclearTanks",
		};
		const UnsignedInt cash = aiPlayer.m_player->getMoney()->countMoney();
		for( size_t i = 0; i < sizeof(kProUpgrades) / sizeof(kProUpgrades[0]); ++i )
		{
			const AsciiString upgName( kProUpgrades[i] );
			const UpgradeTemplate *upg = TheUpgradeCenter->findUpgrade( upgName );
			if( upg == nullptr || upg->getUpgradeType() == UPGRADE_TYPE_OBJECT )
				continue;
			if( aiPlayer.m_player->hasUpgradeComplete( upg ) || aiPlayer.m_player->hasUpgradeInProduction( upg ) )
				continue;
			if( strcmp( kProUpgrades[i], "Upgrade_ChinaChainGuns" ) == 0 && cash < 2000 )
				continue;
			if( TheUpgradeCenter->canAffordUpgrade( aiPlayer.m_player, upg ) && aiPlayer.buildUpgrade( upgName ) )
			{
				break;
			}
		}
	}

	if( aiPlayer.m_player->getMoney()->countMoney() < 1500 )
		return;

	AsciiString supplyCenterName;
	for( BuildListInfo *info = aiPlayer.m_player->getBuildList(); info; info = info->getNext() )
	{
		if( !info->isSupplyBuilding() || info->getTemplateName().isEmpty() )
			continue;
		const ThingTemplate *tmpl = TheThingFactory->findTemplate( info->getTemplateName() );
		if( tmpl && tmpl->isKindOf( KINDOF_STRUCTURE ) && tmpl->isKindOf( KINDOF_CASH_GENERATOR ) )
		{
			supplyCenterName = info->getTemplateName();
			break;
		}
	}
	if( supplyCenterName.isEmpty() )
		return;

	if( aiPlayer.findSupplyCenter( 1000 ) != nullptr )
	{
		aiPlayer.buildBySupplies( 1000, supplyCenterName );
	}
}

//----------------------------------------------------------------------------------------------------------
// GeneralsX @feature fbraz3 27/11/2026 Phase 3 tactical micro, influence map, retreats, capture & hijack (from CnCGeneralsZH-Reforged)
static Bool maverickKnowsAbout( const Object *obj, Int observerNdx )
{
	if( obj == nullptr )
		return FALSE;
	if( observerNdx < 0 )
		return TRUE;
	const ObjectShroudStatus shroud = obj->getShroudedStatus( observerNdx );
	if( obj->isKindOf( KINDOF_STRUCTURE ) )
	{
		if( shroud == OBJECTSHROUD_SHROUDED )
			return FALSE;
	}
	else
	{
		if( shroud > OBJECTSHROUD_PARTIAL_CLEAR )
			return FALSE;
	}
	if( !obj->testStatus( OBJECT_STATUS_STEALTHED ) || obj->testStatus( OBJECT_STATUS_DETECTED ) )
		return TRUE;
	const Player *observer = ThePlayerList ? ThePlayerList->getNthPlayer( observerNdx ) : nullptr;
	return observer != nullptr && observer->getRelationship( obj->getTeam() ) == ALLIES;
}

static Real maverickCombatPower( const Object *obj )
{
	if( obj == nullptr || !obj->isKindOf( KINDOF_CAN_ATTACK ) )
		return 0.0f;
	if( obj->isKindOf( KINDOF_DOZER ) || obj->isKindOf( KINDOF_HARVESTER ) )
		return 0.0f;
	const Int cost = obj->getTemplate()->friend_getBuildCost();
	return (cost > 0) ? (Real)cost : 100.0f;
}

static Real maverickAttackRange( const Object *obj )
{
	if( obj == nullptr )
		return 0.0f;
	const Weapon *w = obj->getCurrentWeapon();
	if( w == nullptr )
		return 0.0f;
	return w->getAttackRange( obj );
}

void MaverickAIStrategy::rebuildInfluence( AIPlayer &aiPlayer )
{
	static const Real INFLUENCE_CELL_SIZE = 100.0f;
	if( !m_influence.isSized() )
	{
		Region3D extent;
		TheTerrainLogic->getExtent( &extent );
		m_influence.reset( extent.lo.x, extent.lo.y, extent.hi.x - extent.lo.x, extent.hi.y - extent.lo.y, INFLUENCE_CELL_SIZE );
		for( Int row = 0; row < m_influence.getRows(); ++row )
		{
			for( Int col = 0; col < m_influence.getCols(); ++col )
			{
				Real x, y;
				m_influence.cellCenter( col, row, &x, &y );
				m_influence.setCellHeight( col, row, TheTerrainLogic->getGroundHeight( x, y ) );
			}
		}
	}

	m_influence.clear();
	const Int me = aiPlayer.m_player->getPlayerIndex();
	for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
	{
		if( obj->isEffectivelyDead() || obj->isKindOf( KINDOF_PROJECTILE ) )
			continue;
		const Bool mine = obj->getControllingPlayer() == aiPlayer.m_player;
		const Relationship relation = aiPlayer.m_player->getRelationship( obj->getTeam() );
		if( !mine && relation != ENEMIES && relation != ALLIES )
			continue;
		const Real power = maverickCombatPower( obj );
		if( power <= 0.0f )
			continue;
		const Real range = maverickAttackRange( obj );
		if( range <= 0.0f )
			continue;
		const Coord3D *pos = obj->getPosition();
		if( mine || relation == ALLIES )
			m_influence.stampFriend( pos->x, pos->y, pos->z, range, power );
		else if( maverickKnowsAbout( obj, me ) )
			m_influence.stampEnemy( pos->x, pos->y, pos->z, range, power );
	}
	m_influence.markBuilt( TheGameLogic->getFrame() );
}

// GeneralsX @feature fbraz3 01/12/2026 Influence-gradient kiting step and high-value target scoring for Maverick AI
static Bool maverickFindBestSafeStep( const AIInfluenceMap &inf, const Coord3D &pos, const Coord3D &baseCenter, Real stepDist, Coord3D &outPos )
{
	static const Real kDirs[8][2] = {
		{  1.0f,  0.0f }, { -1.0f,  0.0f }, {  0.0f,  1.0f }, {  0.0f, -1.0f },
		{  0.70710678f,  0.70710678f }, { -0.70710678f,  0.70710678f },
		{  0.70710678f, -0.70710678f }, { -0.70710678f, -0.70710678f }
	};
	const Real curEnemy = inf.enemyAt( pos.x, pos.y );
	const Real curNet = inf.friendAt( pos.x, pos.y ) - curEnemy;
	Bool found = FALSE;
	Real bestEnemy = curEnemy;
	Real bestNet = curNet;
	Real bestBaseDistSqr = 0.0f;

	for( Int i = 0; i < 8; ++i )
	{
		Coord3D cand;
		cand.x = pos.x + kDirs[i][0] * stepDist;
		cand.y = pos.y + kDirs[i][1] * stepDist;
		cand.z = TheTerrainLogic->getGroundHeight( cand.x, cand.y );
		const Real candEnemy = inf.enemyAt( cand.x, cand.y );
		const Real candNet = inf.friendAt( cand.x, cand.y ) - candEnemy;
		if( candEnemy >= curEnemy && candNet <= curNet + 10.0f )
			continue;

		const Real baseDistSqr = sqr( cand.x - baseCenter.x ) + sqr( cand.y - baseCenter.y );
		if( !found || candNet > bestNet + 1.0f || (WWMath::Fabs( candNet - bestNet ) <= 1.0f && (candEnemy < bestEnemy || baseDistSqr < bestBaseDistSqr)) )
		{
			found = TRUE;
			bestEnemy = candEnemy;
			bestNet = candNet;
			bestBaseDistSqr = baseDistSqr;
			outPos = cand;
		}
	}
	return found;
}

static Real maverickScoreTarget( const Object *attacker, const Object *enemy )
{
	if( attacker == nullptr || enemy == nullptr )
		return -10000.0f;

	Real score = 0.0f;
	if( maverickIsMobileHealer( enemy ) )
		score += 400.0f;

	const ContainModuleInterface *contain = enemy->getContain();
	if( contain != nullptr && contain->isPassengerAllowedToFire() && contain->getContainCount() > 0 )
		score += 320.0f;

	if( enemy->isKindOf( KINDOF_DOZER ) || enemy->isKindOf( KINDOF_HARVESTER ) )
		score += 260.0f;

	const BodyModuleInterface *body = enemy->getBodyModule();
	if( body != nullptr && body->getMaxHealth() > 0.0f )
	{
		const Real hpRatio = WWMath::Div_Safe( body->getHealth(), body->getMaxHealth(), 1.0f );
		if( hpRatio < 0.35f )
			score += 220.0f;
	}

	static const NameKeyType key_StealthDetectorUpdate = NAMEKEY( "StealthDetectorUpdate" );
	if( !enemy->isKindOf( KINDOF_STRUCTURE ) && enemy->findUpdateModule( key_StealthDetectorUpdate ) != nullptr )
		score += 180.0f;

	const Coord3D *aPos = attacker->getPosition();
	const Coord3D *ePos = enemy->getPosition();
	const Real dist = WWMath::Sqrtf( sqr( aPos->x - ePos->x ) + sqr( aPos->y - ePos->y ) );
	score -= dist * 0.1f;
	return score;
}

static Bool maverickIsPureAASupport( const Object *unit )
{
	if( unit == nullptr || !unit->isKindOf( KINDOF_CAN_ATTACK ) )
		return TRUE;
	const ThingTemplate *t = unit->getTemplate();
	return maverickTemplateCanAttackAir( t ) &&
		!maverickTemplatePreferredAgainst( t, KINDOF_VEHICLE ) &&
		!maverickTemplatePreferredAgainst( t, KINDOF_INFANTRY );
}

static Bool maverickInTeamArray( const Team *team, const Team *const *arr, Int count )
{
	for( Int i = 0; i < count; ++i )
	{
		if( arr[ i ] == team )
			return TRUE;
	}
	return FALSE;
}

// GeneralsX @feature fbraz3 02/12/2026 Combined-arms role helpers: heavy frontline screens protecting long-range siege/artillery
static Bool maverickIsLongRangeSiege( const Object *unit )
{
	if( unit == nullptr || unit->isKindOf( KINDOF_STRUCTURE ) || unit->isKindOf( KINDOF_AIRCRAFT ) )
		return FALSE;
	return maverickAttackRange( unit ) >= 300.0f;
}

static Bool maverickIsHeavyFrontliner( const Object *unit )
{
	if( unit == nullptr || !unit->isKindOf( KINDOF_VEHICLE ) || !unit->isKindOf( KINDOF_CAN_ATTACK ) ||
		unit->isKindOf( KINDOF_AIRCRAFT ) || unit->isKindOf( KINDOF_DOZER ) || unit->isKindOf( KINDOF_HARVESTER ) )
		return FALSE;
	if( maverickIsPureAASupport( unit ) || maverickAttackRange( unit ) >= 300.0f )
		return FALSE;
	const BodyModuleInterface *body = unit->getBodyModule();
	return body != nullptr && body->getMaxHealth() >= 300.0f;
}

static Coord3D maverickComputeOffsetToward( const Coord3D &from, const Coord3D &toward, Real dist )
{
	const Real dx = toward.x - from.x;
	const Real dy = toward.y - from.y;
	const Real len = WWMath::Sqrtf( dx * dx + dy * dy );
	if( len <= 1.0f )
		return from;
	const Real step = std::min<Real>( dist, len * 0.8f );
	Coord3D res;
	res.x = from.x + WWMath::Div_Safe( dx, len, 0.0f ) * step;
	res.y = from.y + WWMath::Div_Safe( dy, len, 0.0f ) * step;
	res.z = TheTerrainLogic->getGroundHeight( res.x, res.y );
	return res;
}

struct MaverickCombatAllyInfo
{
	Object *obj;
	Real x;
	Real y;
	Bool canAttack;
	Int neighbors350;
	Int neighbors450;
};

static void maverickBuildCombatAllies( const Player *player, std::vector<MaverickCombatAllyInfo> &out )
{
	out.clear();
	for( Object *ally = TheGameLogic->getFirstObject(); ally; ally = ally->getNextObject() )
	{
		if( ally->isEffectivelyDead() || ally->isContained() || ally->getControllingPlayer() != player )
			continue;
		if( ally->isKindOf( KINDOF_STRUCTURE ) || ally->isKindOf( KINDOF_AIRCRAFT ) || ally->isKindOf( KINDOF_DOZER ) || ally->isKindOf( KINDOF_HARVESTER ) )
			continue;
		if( maverickIsPureAASupport( ally ) )
			continue;
		if( maverickIsSleepingUnit( ally ) )
			continue;
		MaverickCombatAllyInfo info;
		info.obj = ally;
		info.x = ally->getPosition()->x;
		info.y = ally->getPosition()->y;
		info.canAttack = ally->isKindOf( KINDOF_CAN_ATTACK );
		info.neighbors350 = 0;
		info.neighbors450 = 0;
		out.push_back( info );
	}
	const size_t n = out.size();
	for( size_t i = 0; i < n; ++i )
	{
		for( size_t j = i + 1; j < n; ++j )
		{
			const Real dx = out[ i ].x - out[ j ].x;
			const Real dy = out[ i ].y - out[ j ].y;
			const Real dSqr = dx * dx + dy * dy;
			if( dSqr <= sqr( 450.0f ) )
			{
				++out[ i ].neighbors450;
				++out[ j ].neighbors450;
				if( dSqr <= sqr( 350.0f ) )
				{
					++out[ i ].neighbors350;
					++out[ j ].neighbors350;
				}
			}
		}
	}
}

void MaverickAIStrategy::doTactics( AIPlayer &aiPlayer )
{
	if( aiPlayer.m_player == nullptr || !aiPlayer.m_player->isPlayableSide() || !aiPlayer.m_baseCenterSet )
		return;
	// GeneralsX @bugfix fbraz3 19/12/2026 Skip tactics during cutscenes and gate offensive actions during Challenge grace period
	if( isCutsceneActive() )
		return;
	const Bool challengeMatch = isGeneralsChallengeMatch();
	const Bool offenseSuppressed = isOffenseSuppressed();

	const UnsignedInt now = TheGameLogic->getFrame();
	if( !m_influence.isBuilt() || now - m_influence.getBuiltFrame() >= (UnsignedInt)LOGICFRAMES_PER_SECOND )
		rebuildInfluence( aiPlayer );

	if( --m_tacticsTimer > 0 )
		return;
	m_tacticsTimer = LOGICFRAMES_PER_SECOND / 2;

	const Real homeRadiusSqr = sqr( aiPlayer.m_baseRadius * 1.25f );
	const Int me = aiPlayer.m_player->getPlayerIndex();
	const Bool baseUnderAttack = m_influence.enemyAt( aiPlayer.m_baseCenter.x, aiPlayer.m_baseCenter.y ) > m_influence.friendAt( aiPlayer.m_baseCenter.x, aiPlayer.m_baseCenter.y ) * 0.5f;

	// GeneralsX @performance fbraz3 03/12/2026 Lazily cache combat allies & neighbor counts once per doTactics pass when needed
	std::vector<MaverickCombatAllyInfo> combatAllies;
	Bool combatAlliesBuilt = FALSE;

	const Team *assemblingTeams[64];
	Int numAssembling = 0;
	for( DLINK_ITERATOR<TeamInQueue> qIt = aiPlayer.iterate_TeamBuildQueue(); !qIt.done() && numAssembling < 64; qIt.advance() )
	{
		if( qIt.cur() && qIt.cur()->m_team != nullptr && qIt.cur()->m_team != aiPlayer.m_player->getDefaultTeam() )
			assemblingTeams[ numAssembling++ ] = qIt.cur()->m_team;
	}
	for( DLINK_ITERATOR<TeamInQueue> qIt = aiPlayer.iterate_TeamReadyQueue(); !qIt.done() && numAssembling < 64; qIt.advance() )
	{
		if( qIt.cur() && qIt.cur()->m_team != nullptr && qIt.cur()->m_team != aiPlayer.m_player->getDefaultTeam() &&
			!maverickInTeamArray( qIt.cur()->m_team, assemblingTeams, numAssembling ) )
		{
			assemblingTeams[ numAssembling++ ] = qIt.cur()->m_team;
		}
	}

	// GeneralsX @feature fbraz3 01/12/2026 Identify threatened eco/base assets for dynamic mobile defense, exposed supplies for guards, and enemy harvesters for flank raids
	Coord3D threatenedAssetPos = aiPlayer.m_baseCenter;
	Real highestAssetThreat = 0.0f;
	Object *flankHarvester = nullptr;
	Real bestHarvesterDistSqr = 0.0f;
	Int totalGroundCombat = 0;
	Coord3D exposedSupplies[8];
	Int numExposedSupplies = 0;
	for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
	{
		if( obj->isEffectivelyDead() )
			continue;
		const Coord3D *oPos = obj->getPosition();
		if( obj->getControllingPlayer() == aiPlayer.m_player )
		{
			if( !obj->isContained() && !obj->isKindOf( KINDOF_STRUCTURE ) && !obj->isKindOf( KINDOF_AIRCRAFT ) &&
				!obj->isKindOf( KINDOF_DOZER ) && !obj->isKindOf( KINDOF_HARVESTER ) && !maverickIsPureAASupport( obj ) &&
				obj->isKindOf( KINDOF_CAN_ATTACK ) )
			{
				++totalGroundCombat;
			}
			if( obj->isKindOf( KINDOF_CASH_GENERATOR ) && !obj->testStatus( OBJECT_STATUS_UNDER_CONSTRUCTION ) && !obj->testStatus( OBJECT_STATUS_SOLD ) )
			{
				Bool hasStaticDef = FALSE;
				for( Object *def = TheGameLogic->getFirstObject(); def; def = def->getNextObject() )
				{
					if( def->isEffectivelyDead() || def->getControllingPlayer() != aiPlayer.m_player || !def->isKindOf( KINDOF_STRUCTURE ) || def->testStatus( OBJECT_STATUS_SOLD ) )
						continue;
					if( !def->isKindOf( KINDOF_FS_BASE_DEFENSE ) && !(def->getContain() != nullptr && def->getContain()->isTunnelContain()) )
						continue;
					if( sqr( def->getPosition()->x - oPos->x ) + sqr( def->getPosition()->y - oPos->y ) <= sqr( 380.0f ) )
					{
						hasStaticDef = TRUE;
						break;
					}
				}
				if( !hasStaticDef && numExposedSupplies < 8 )
					exposedSupplies[ numExposedSupplies++ ] = *oPos;
			}
			if( obj->isKindOf( KINDOF_CASH_GENERATOR ) || obj->isKindOf( KINDOF_DOZER ) || obj->isKindOf( KINDOF_HARVESTER ) )
			{
				const Real eThreat = m_influence.enemyAt( oPos->x, oPos->y );
				const Real fPower = m_influence.friendAt( oPos->x, oPos->y );
				if( eThreat > fPower * 0.75f && eThreat > highestAssetThreat )
				{
					highestAssetThreat = eThreat;
					threatenedAssetPos = *oPos;
				}
			}
		}
		else if( aiPlayer.m_player->getRelationship( obj->getTeam() ) == ENEMIES && maverickKnowsAbout( obj, me ) )
		{
			if( (obj->isKindOf( KINDOF_HARVESTER ) || obj->isKindOf( KINDOF_DOZER )) && m_influence.enemyAt( oPos->x, oPos->y ) <= 300.0f )
			{
				const Real d = sqr( oPos->x - aiPlayer.m_baseCenter.x ) + sqr( oPos->y - aiPlayer.m_baseCenter.y );
				if( flankHarvester == nullptr || d < bestHarvesterDistSqr )
				{
					flankHarvester = obj;
					bestHarvesterDistSqr = d;
				}
			}
		}
	}

	Coord3D exposedSupplyPos = aiPlayer.m_baseCenter;
	Bool hasExposedSupply = FALSE;
	for( Int s = 0; s < numExposedSupplies; ++s )
	{
		Bool hasMobileGuard = FALSE;
		for( Object *ally = TheGameLogic->getFirstObject(); ally; ally = ally->getNextObject() )
		{
			if( ally->isEffectivelyDead() || ally->isContained() || ally->getControllingPlayer() != aiPlayer.m_player )
				continue;
			if( ally->isKindOf( KINDOF_STRUCTURE ) || ally->isKindOf( KINDOF_AIRCRAFT ) ||
				ally->isKindOf( KINDOF_DOZER ) || ally->isKindOf( KINDOF_HARVESTER ) || maverickIsPureAASupport( ally ) )
				continue;
			if( !ally->isKindOf( KINDOF_CAN_ATTACK ) )
				continue;
			if( sqr( ally->getPosition()->x - exposedSupplies[ s ].x ) + sqr( ally->getPosition()->y - exposedSupplies[ s ].y ) <= sqr( 360.0f ) )
			{
				hasMobileGuard = TRUE;
				break;
			}
		}
		if( !hasMobileGuard )
		{
			exposedSupplyPos = exposedSupplies[ s ];
			hasExposedSupply = TRUE;
			break;
		}
	}

	// Find any frontline long-range siege/artillery unit lacking a heavy frontline screen
	Object *exposedArtillery = nullptr;
	for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
	{
		if( obj->isEffectivelyDead() || obj->isContained() || obj->getControllingPlayer() != aiPlayer.m_player )
			continue;
		if( !maverickIsLongRangeSiege( obj ) )
			continue;
		const Coord3D *aPos = obj->getPosition();
		const Real artDistHomeSqr = sqr( aPos->x - aiPlayer.m_baseCenter.x ) + sqr( aPos->y - aiPlayer.m_baseCenter.y );
		if( artDistHomeSqr <= homeRadiusSqr )
			continue;
		Int frontScreens = 0;
		for( Object *ally = TheGameLogic->getFirstObject(); ally; ally = ally->getNextObject() )
		{
			if( ally == obj || ally->isEffectivelyDead() || ally->isContained() || ally->getControllingPlayer() != aiPlayer.m_player )
				continue;
			if( !maverickIsHeavyFrontliner( ally ) )
				continue;
			const Coord3D *fPos = ally->getPosition();
			if( sqr( fPos->x - aPos->x ) + sqr( fPos->y - aPos->y ) > sqr( 350.0f ) )
				continue;
			const Real allyDistHome = WWMath::Sqrtf( sqr( fPos->x - aiPlayer.m_baseCenter.x ) + sqr( fPos->y - aiPlayer.m_baseCenter.y ) );
			const Real artDistHome = WWMath::Sqrtf( artDistHomeSqr );
			if( allyDistHome >= artDistHome - 80.0f )
			{
				++frontScreens;
				if( frontScreens >= 2 )
					break;
			}
		}
		if( frontScreens < 2 )
		{
			exposedArtillery = obj;
			break;
		}
	}

	Object *threatenedRaider = nullptr;
	if( highestAssetThreat > 0.0f )
	{
		Real bestRaiderDistSqr = sqr( 900.0f );
		for( Object *enemy = TheGameLogic->getFirstObject(); enemy; enemy = enemy->getNextObject() )
		{
			if( enemy->isEffectivelyDead() || aiPlayer.m_player->getRelationship( enemy->getTeam() ) != ENEMIES || !maverickKnowsAbout( enemy, me ) )
				continue;
			const Real d = sqr( enemy->getPosition()->x - threatenedAssetPos.x ) + sqr( enemy->getPosition()->y - threatenedAssetPos.y );
			if( d < bestRaiderDistSqr )
			{
				bestRaiderDistSqr = d;
				threatenedRaider = enemy;
			}
		}
	}

	const Bool defendingHome = (baseUnderAttack || threatenedRaider != nullptr);
	Int defendersSent = 0;
	Int supplyGuardsSent = 0;
	Int artilleryEscortsSent = 0;
	Int detectorEscortsSent = 0;
	Int flankersSent = 0;
	Int fogPressSent = 0;

	for( Player::PlayerTeamList::const_iterator t = aiPlayer.m_player->getPlayerTeams()->begin(); t != aiPlayer.m_player->getPlayerTeams()->end(); ++t )
	{
		// GeneralsX @bugfix fbraz3 19/12/2026 Leave map-scripted base/perimeter defense teams guarding their assigned positions
		const TeamTemplateInfo *teamInfo = (*t)->getTemplateInfo();
		if( teamInfo && (teamInfo->m_isBaseDefense || teamInfo->m_isPerimeterDefense) )
			continue;

		for( DLINK_ITERATOR<Team> iter = (*t)->iterate_TeamInstanceList(); !iter.done(); iter.advance() )
		{
			Team *team = iter.cur();
			if( team == nullptr )
				continue;
			const Bool isTeamAssembling = maverickInTeamArray( team, assemblingTeams, numAssembling );

			for( DLINK_ITERATOR<Object> objIter = team->iterate_TeamMemberList(); !objIter.done(); objIter.advance() )
			{
				Object *unit = objIter.cur();
				if( unit == nullptr || unit->isEffectivelyDead() || unit->isContained() )
					continue;
				if( unit->isKindOf( KINDOF_STRUCTURE ) || unit->isKindOf( KINDOF_DOZER ) || unit->isKindOf( KINDOF_HARVESTER ) || unit->isKindOf( KINDOF_AIRCRAFT ) )
					continue;
				if( unit->getID() == m_capturerID || unit->getID() == m_hijackerID || unit->getID() == m_scoutID[0] || unit->getID() == m_scoutID[1] )
					continue;
				if( maverickIsSleepingUnit( unit ) )
					continue;
				AIUpdateInterface *ai = unit->getAI();
				if( ai == nullptr )
					continue;

				const Coord3D *pos = unit->getPosition();

				// GeneralsX @feature fbraz3 01/12/2026 Escort mobile healers (e.g., Ambulance) behind active combat blobs
				if( maverickIsMobileHealer( unit ) )
				{
					Object *bestFrontBlob = nullptr;
					Real bestFrontBlobSqr = 0.0f;
					Object *bestAnyBlob = nullptr;
					Real bestAnyBlobSqr = 0.0f;
					Object *bestFrontSolo = nullptr;
					Real bestFrontSoloSqr = 0.0f;
					Object *bestAnyCombat = nullptr;
					Real bestAnyCombatSqr = 0.0f;
					if( !combatAlliesBuilt )
					{
						maverickBuildCombatAllies( aiPlayer.m_player, combatAllies );
						combatAlliesBuilt = TRUE;
					}
					const size_t numCombatAllies = combatAllies.size();
					for( size_t ci = 0; ci < numCombatAllies; ++ci )
					{
						const MaverickCombatAllyInfo &ca = combatAllies[ ci ];
						if( ca.obj == unit || !ca.canAttack )
							continue;
						Object *ally = ca.obj;
						const Real d = sqr( ca.x - pos->x ) + sqr( ca.y - pos->y );
						const Real dHome = sqr( ca.x - aiPlayer.m_baseCenter.x ) + sqr( ca.y - aiPlayer.m_baseCenter.y );
						const Bool inBlob = (ca.neighbors350 >= 1);
						if( dHome > homeRadiusSqr )
						{
							if( inBlob && (bestFrontBlob == nullptr || d < bestFrontBlobSqr) )
							{
								bestFrontBlob = ally;
								bestFrontBlobSqr = d;
							}
							if( bestFrontSolo == nullptr || d < bestFrontSoloSqr )
							{
								bestFrontSolo = ally;
								bestFrontSoloSqr = d;
							}
						}
						if( inBlob && (bestAnyBlob == nullptr || d < bestAnyBlobSqr) )
						{
							bestAnyBlob = ally;
							bestAnyBlobSqr = d;
						}
						if( bestAnyCombat == nullptr || d < bestAnyCombatSqr )
						{
							bestAnyCombat = ally;
							bestAnyCombatSqr = d;
						}
					}
					Object *escortTarget = bestFrontBlob ? bestFrontBlob : (bestAnyBlob ? bestAnyBlob : (bestFrontSolo ? bestFrontSolo : bestAnyCombat));
					if( escortTarget != nullptr )
					{
						const Coord3D *cPos = escortTarget->getPosition();
						const Real bx = aiPlayer.m_baseCenter.x - cPos->x;
						const Real by = aiPlayer.m_baseCenter.y - cPos->y;
						const Real blen = WWMath::Sqrtf( bx * bx + by * by );
						if( blen > 1.0f )
						{
							Coord3D escort;
							escort.x = cPos->x + WWMath::Div_Safe( bx, blen, 0.0f ) * 140.0f;
							escort.y = cPos->y + WWMath::Div_Safe( by, blen, 0.0f ) * 140.0f;
							escort.z = TheTerrainLogic->getGroundHeight( escort.x, escort.y );
							if( sqr( pos->x - escort.x ) + sqr( pos->y - escort.y ) > sqr( 180.0f ) )
								ai->aiMoveToPosition( &escort, CMD_FROM_AI );
						}
					}
					continue;
				}

				const Real distHomeSqr = sqr( pos->x - aiPlayer.m_baseCenter.x ) + sqr( pos->y - aiPlayer.m_baseCenter.y );
				const Bool isPureAASupport = maverickIsPureAASupport( unit );

				// Keep non-combat detectors (e.g. Radar Van) escorting frontline blobs and keep pure AA/support escorted
				if( !offenseSuppressed && isPureAASupport && distHomeSqr <= homeRadiusSqr && !unit->isKindOf( KINDOF_CAN_ATTACK ) &&
					ai->isIdle() && detectorEscortsSent < 1 )
				{
					Object *bestFrontBlob = nullptr;
					Real bestFrontBlobSqr = 0.0f;
					if( !combatAlliesBuilt )
					{
						maverickBuildCombatAllies( aiPlayer.m_player, combatAllies );
						combatAlliesBuilt = TRUE;
					}
					const size_t numCombatAllies = combatAllies.size();
					for( size_t ci = 0; ci < numCombatAllies; ++ci )
					{
						const MaverickCombatAllyInfo &ca = combatAllies[ ci ];
						if( ca.obj == unit || !ca.canAttack )
							continue;
						Object *ally = ca.obj;
						const Real dHome = sqr( ca.x - aiPlayer.m_baseCenter.x ) + sqr( ca.y - aiPlayer.m_baseCenter.y );
						if( dHome <= homeRadiusSqr || ca.neighbors350 < 1 )
							continue;
						const Real d = sqr( ca.x - pos->x ) + sqr( ca.y - pos->y );
						if( bestFrontBlob == nullptr || d < bestFrontBlobSqr )
						{
							bestFrontBlob = ally;
							bestFrontBlobSqr = d;
						}
					}
					if( bestFrontBlob != nullptr )
					{
						Coord3D escort = maverickComputeOffsetToward( *bestFrontBlob->getPosition(), aiPlayer.m_baseCenter, 160.0f );
						ai->aiMoveToPosition( &escort, CMD_FROM_AI );
						++detectorEscortsSent;
						continue;
					}
				}
				if( !offenseSuppressed && isPureAASupport && distHomeSqr > homeRadiusSqr )
				{
					Bool hasNearbyAlly = FALSE;
					Object *nearestCombat = nullptr;
					Real nearestCombatSqr = 0.0f;
					for( Object *ally = TheGameLogic->getFirstObject(); ally; ally = ally->getNextObject() )
					{
						if( ally == unit || ally->isEffectivelyDead() || ally->isContained() || ally->getControllingPlayer() != aiPlayer.m_player )
							continue;
						if( !ally->isKindOf( KINDOF_CAN_ATTACK ) || ally->isKindOf( KINDOF_STRUCTURE ) || ally->isKindOf( KINDOF_AIRCRAFT ) || ally->isKindOf( KINDOF_DOZER ) || ally->isKindOf( KINDOF_HARVESTER ) )
							continue;
						const Real d = sqr( ally->getPosition()->x - pos->x ) + sqr( ally->getPosition()->y - pos->y );
						if( d <= sqr( 450.0f ) )
						{
							hasNearbyAlly = TRUE;
							break;
						}
						if( nearestCombat == nullptr || d < nearestCombatSqr )
						{
							nearestCombat = ally;
							nearestCombatSqr = d;
						}
					}
					if( !hasNearbyAlly )
					{
						Coord3D regroup = (nearestCombat != nullptr) ? *nearestCombat->getPosition() : aiPlayer.m_baseCenter;
						ai->aiMoveToPosition( &regroup, CMD_FROM_AI );
						continue;
					}
				}

				const BodyModuleInterface *body = unit->getBodyModule();
				const Real maxHp = (body != nullptr) ? body->getMaxHealth() : 0.0f;
				const Real hpRatio = (body != nullptr && maxHp > 0.0f) ? WWMath::Div_Safe( body->getHealth(), maxHp, 1.0f ) : 1.0f;

				// GeneralsX @feature fbraz3 01/12/2026 Combat transport loading (multi-slot, staging-friendly) and low-HP evacuation
				ContainModuleInterface *contain = unit->getContain();
				const Bool isCombatTransport = (contain != nullptr && contain->isPassengerAllowedToFire());
				if( isCombatTransport )
				{
					if( hpRatio < 0.20f && contain->getContainCount() > 0 )
					{
						ai->aiEvacuate( FALSE, CMD_FROM_AI );
						continue;
					}
					const Bool nearStaging = (distHomeSqr <= sqr( aiPlayer.m_baseRadius * 2.0f ));
					if( (ai->isIdle() || nearStaging) && contain->getContainMax() > 0 && contain->getContainCount() < (UnsignedInt)contain->getContainMax() )
					{
						UnsignedInt slotsLeft = (UnsignedInt)contain->getContainMax() - contain->getContainCount();
						for( Object *ally = TheGameLogic->getFirstObject(); ally && slotsLeft > 0; ally = ally->getNextObject() )
						{
							if( ally == unit || ally->isEffectivelyDead() || ally->isContained() || ally->getControllingPlayer() != aiPlayer.m_player )
								continue;
							if( !ally->isKindOf( KINDOF_INFANTRY ) || ally->isKindOf( KINDOF_DOZER ) || ally->isKindOf( KINDOF_HARVESTER ) )
								continue;
							if( ally->getID() == m_capturerID || ally->getID() == m_hijackerID || ally->getID() == m_scoutID[0] || ally->getID() == m_scoutID[1] )
								continue;
							if( maverickIsProtectedScriptTeam( ally->getTeam() ) || maverickIsSleepingUnit( ally ) )
								continue;
							AIUpdateInterface *infAI = ally->getAI();
							if( infAI == nullptr || infAI->isAttacking() )
								continue;
							if( !contain->isValidContainerFor( ally, true ) )
								continue;
							const Real d = sqr( ally->getPosition()->x - pos->x ) + sqr( ally->getPosition()->y - pos->y );
							if( d <= sqr( 600.0f ) )
							{
								infAI->aiEnter( unit, CMD_FROM_AI );
								--slotsLeft;
							}
						}
					}
				}

				if( isTeamAssembling )
					continue;
				if( !baseUnderAttack && hpRatio < 0.70f && distHomeSqr <= homeRadiusSqr )
					continue;

				// GeneralsX @feature fbraz3 01/12/2026 Dynamic mobile defense around threatened supplies/dozers (prioritized over raids)
				if( threatenedRaider != nullptr && defendersSent < 4 && ai->isIdle() && hpRatio >= 0.55f &&
					!isPureAASupport && unit->isKindOf( KINDOF_CAN_ATTACK ) && distHomeSqr <= sqr( aiPlayer.m_baseRadius * 2.5f ) )
				{
					const Real dRaiderSqr = sqr( pos->x - threatenedRaider->getPosition()->x ) + sqr( pos->y - threatenedRaider->getPosition()->y );
					if( dRaiderSqr <= sqr( 1200.0f ) && unit->isAbleToAttack() &&
						unit->getAbleToAttackSpecificObject( ATTACK_NEW_TARGET, threatenedRaider, CMD_FROM_AI ) >= ATTACKRESULT_POSSIBLE_AFTER_MOVING )
					{
						ai->aiAttackObject( threatenedRaider, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
						++defendersSent;
						continue;
					}
				}

				// GeneralsX @feature fbraz3 01/12/2026 Assign 1 mobile guard to unprotected Supply Center / expansion
				if( !defendingHome && hasExposedSupply && supplyGuardsSent < 1 && totalGroundCombat >= 4 && ai->isIdle() && hpRatio >= 0.70f &&
					!isPureAASupport && unit->isKindOf( KINDOF_CAN_ATTACK ) && distHomeSqr <= sqr( aiPlayer.m_baseRadius * 2.5f ) )
				{
					ai->aiGuardPosition( &exposedSupplyPos, GUARDMODE_NORMAL, CMD_FROM_AI );
					++supplyGuardsSent;
					continue;
				}

				const Real range = maverickAttackRange( unit );

				// GeneralsX @feature fbraz3 01/12/2026 Paired or loaded-transport flank harassment only (never solo trickle vehicles)
				if( !offenseSuppressed && !defendingHome && flankHarvester != nullptr && flankersSent < 2 && ai->isIdle() && hpRatio >= 0.75f &&
					!isPureAASupport && unit->isKindOf( KINDOF_VEHICLE ) && unit->isKindOf( KINDOF_CAN_ATTACK ) && range < 300.0f &&
					unit->isAbleToAttack() && unit->getAbleToAttackSpecificObject( ATTACK_NEW_TARGET, flankHarvester, CMD_FROM_AI ) >= ATTACKRESULT_POSSIBLE_AFTER_MOVING )
				{
					const Bool isLoadedRaider = (isCombatTransport && contain->getContainCount() >= 2);
					Object *partner = nullptr;
					if( !isLoadedRaider )
					{
						Real bestPartnerSqr = sqr( 350.0f );
						for( Object *ally = TheGameLogic->getFirstObject(); ally; ally = ally->getNextObject() )
						{
							if( ally == unit || ally->isEffectivelyDead() || ally->isContained() || ally->getControllingPlayer() != aiPlayer.m_player )
								continue;
							if( maverickInTeamArray( ally->getTeam(), assemblingTeams, numAssembling ) )
								continue;
							if( maverickIsProtectedScriptTeam( ally->getTeam() ) || maverickIsSleepingUnit( ally ) )
								continue;
							if( !ally->isKindOf( KINDOF_VEHICLE ) || !ally->isKindOf( KINDOF_CAN_ATTACK ) || ally->isKindOf( KINDOF_AIRCRAFT ) ||
								ally->isKindOf( KINDOF_DOZER ) || ally->isKindOf( KINDOF_HARVESTER ) || maverickIsPureAASupport( ally ) )
								continue;
							if( ally->getID() == m_capturerID || ally->getID() == m_hijackerID || ally->getID() == m_scoutID[0] || ally->getID() == m_scoutID[1] )
								continue;
							AIUpdateInterface *pAI = ally->getAI();
							const BodyModuleInterface *pBody = ally->getBodyModule();
							const Real pMaxHp = (pBody != nullptr) ? pBody->getMaxHealth() : 0.0f;
							const Real pHp = (pBody != nullptr && pMaxHp > 0.0f) ? WWMath::Div_Safe( pBody->getHealth(), pMaxHp, 1.0f ) : 1.0f;
							if( pAI == nullptr || !pAI->isIdle() || pHp < 0.75f || maverickAttackRange( ally ) >= 300.0f )
								continue;
							const Real d = sqr( ally->getPosition()->x - pos->x ) + sqr( ally->getPosition()->y - pos->y );
							if( d <= bestPartnerSqr && ally->isAbleToAttack() &&
								ally->getAbleToAttackSpecificObject( ATTACK_NEW_TARGET, flankHarvester, CMD_FROM_AI ) >= ATTACKRESULT_POSSIBLE_AFTER_MOVING )
							{
								bestPartnerSqr = d;
								partner = ally;
							}
						}
					}
					if( isLoadedRaider || partner != nullptr )
					{
						ai->aiAttackObject( flankHarvester, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
						++flankersSent;
						if( partner != nullptr )
						{
							partner->getAI()->aiAttackObject( flankHarvester, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
							++flankersSent;
						}
						continue;
					}
				}

				if( distHomeSqr <= homeRadiusSqr )
					continue;

				const Real enemyThreat = m_influence.enemyAt( pos->x, pos->y );
				const Real friendPower = m_influence.friendAt( pos->x, pos->y );

				// Keep long-range siege/artillery and loaded combat transports kiting to safer influence cells
				const Bool shouldArtilleryKite = (range >= 300.0f && enemyThreat > 0.0f && !ai->isMoving());
				const Bool shouldTransportKite = (isCombatTransport && contain->getContainCount() > 0 && range >= 140.0f && enemyThreat > friendPower * 1.1f && !ai->isMoving());
				if( shouldArtilleryKite || shouldTransportKite )
				{
					Coord3D back;
					if( maverickFindBestSafeStep( m_influence, *pos, aiPlayer.m_baseCenter, 150.0f, back ) )
					{
						ai->aiAttackMoveToPosition( &back, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
						continue;
					}
				}

				// Keep long-range siege/artillery behind its heavy frontline screen
				if( maverickIsLongRangeSiege( unit ) )
				{
					Object *screenAlly = nullptr;
					Real bestScreenSqr = sqr( 650.0f );
					const Real unitDistHome = WWMath::Sqrtf( distHomeSqr );
					for( Object *ally = TheGameLogic->getFirstObject(); ally; ally = ally->getNextObject() )
					{
						if( ally == unit || ally->isEffectivelyDead() || ally->isContained() || ally->getControllingPlayer() != aiPlayer.m_player )
							continue;
						if( !maverickIsHeavyFrontliner( ally ) )
							continue;
						const Real d = sqr( ally->getPosition()->x - pos->x ) + sqr( ally->getPosition()->y - pos->y );
						if( d > bestScreenSqr )
							continue;
						const Real allyDistHome = WWMath::Sqrtf( sqr( ally->getPosition()->x - aiPlayer.m_baseCenter.x ) + sqr( ally->getPosition()->y - aiPlayer.m_baseCenter.y ) );
						if( unitDistHome > allyDistHome + 80.0f )
						{
							bestScreenSqr = d;
							screenAlly = ally;
						}
					}
					if( screenAlly != nullptr )
					{
						Coord3D standoff = maverickComputeOffsetToward( *screenAlly->getPosition(), aiPlayer.m_baseCenter, 200.0f );
						if( sqr( pos->x - standoff.x ) + sqr( pos->y - standoff.y ) > sqr( 120.0f ) )
						{
							ai->aiAttackMoveToPosition( &standoff, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
							continue;
						}
					}
				}

				// Focus-fire high-value targets (Ambulances, loaded transports, Dozers/Harvesters, red-HP units, detectors)
				if( ai->isIdle() && unit->isKindOf( KINDOF_CAN_ATTACK ) && unit->isAbleToAttack() && enemyThreat > 0.0f )
				{
					Object *bestTarget = nullptr;
					Real bestScore = 150.0f;
					const Real scanRadiusSqr = sqr( range + 220.0f );
					for( Object *enemy = TheGameLogic->getFirstObject(); enemy; enemy = enemy->getNextObject() )
					{
						if( enemy->isEffectivelyDead() || aiPlayer.m_player->getRelationship( enemy->getTeam() ) != ENEMIES || !maverickKnowsAbout( enemy, me ) )
							continue;
						const Real dSqr = sqr( enemy->getPosition()->x - pos->x ) + sqr( enemy->getPosition()->y - pos->y );
						if( dSqr > scanRadiusSqr )
							continue;
						if( unit->getAbleToAttackSpecificObject( ATTACK_NEW_TARGET, enemy, CMD_FROM_AI ) < ATTACKRESULT_POSSIBLE_AFTER_MOVING )
							continue;
						const Real score = maverickScoreTarget( unit, enemy );
						if( score > bestScore )
						{
							bestScore = score;
							bestTarget = enemy;
						}
					}
					if( bestTarget != nullptr )
					{
						ai->aiAttackObject( bestTarget, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
						continue;
					}
				}

				// Position heavy frontline armor ahead of exposed long-range artillery
				if( !offenseSuppressed && !defendingHome && exposedArtillery != nullptr && artilleryEscortsSent < 2 &&
					maverickIsHeavyFrontliner( unit ) && ai->isIdle() && hpRatio >= 0.55f && enemyThreat == 0.0f )
				{
					const Coord3D *artPos = exposedArtillery->getPosition();
					if( sqr( pos->x - artPos->x ) + sqr( pos->y - artPos->y ) <= sqr( 700.0f ) )
					{
						Coord3D forwardRef;
						if( m_maverickLastEnemyFrame > 0 && (now - m_maverickLastEnemyFrame) <= (UnsignedInt)(90 * LOGICFRAMES_PER_SECOND) &&
							sqr( m_maverickLastEnemyPos.x - artPos->x ) + sqr( m_maverickLastEnemyPos.y - artPos->y ) > sqr( 200.0f ) )
						{
							forwardRef = m_maverickLastEnemyPos;
						}
						else
						{
							forwardRef.x = artPos->x + (artPos->x - aiPlayer.m_baseCenter.x);
							forwardRef.y = artPos->y + (artPos->y - aiPlayer.m_baseCenter.y);
							forwardRef.z = TheTerrainLogic->getGroundHeight( forwardRef.x, forwardRef.y );
						}
						Coord3D screenPos = maverickComputeOffsetToward( *artPos, forwardRef, 180.0f );
						if( sqr( pos->x - screenPos.x ) + sqr( pos->y - screenPos.y ) > sqr( 140.0f ) )
						{
							ai->aiAttackMoveToPosition( &screenPos, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
							++artilleryEscortsSent;
							continue;
						}
					}
				}

				// GeneralsX @feature fbraz3 01/12/2026 Regroup lone stragglers and push cohesive blobs together across Fog of War
				if( !isPureAASupport && enemyThreat == 0.0f && ai->isIdle() && unit->isKindOf( KINDOF_CAN_ATTACK ) )
				{
					if( !combatAlliesBuilt )
					{
						maverickBuildCombatAllies( aiPlayer.m_player, combatAllies );
						combatAlliesBuilt = TRUE;
					}
					const size_t numCombatAllies = combatAllies.size();
					Int nearbyAllies = 0;
					for( size_t ci = 0; ci < numCombatAllies; ++ci )
					{
						if( combatAllies[ ci ].obj == unit )
						{
							nearbyAllies = combatAllies[ ci ].neighbors450;
							break;
						}
					}
					if( !offenseSuppressed && nearbyAllies == 0 )
					{
						Object *blobAnchor = nullptr;
						Real bestAnchorSqr = 0.0f;
						for( size_t ci = 0; ci < numCombatAllies; ++ci )
						{
							const MaverickCombatAllyInfo &ca = combatAllies[ ci ];
							if( ca.obj == unit || ca.neighbors450 < 1 )
								continue;
							Object *ally = ca.obj;
							const Real d = sqr( ca.x - pos->x ) + sqr( ca.y - pos->y );
							if( blobAnchor == nullptr || d < bestAnchorSqr )
							{
								blobAnchor = ally;
								bestAnchorSqr = d;
							}
						}
						Coord3D regroup = (blobAnchor != nullptr) ? *blobAnchor->getPosition() : aiPlayer.m_baseCenter;
						ai->aiMoveToPosition( &regroup, CMD_FROM_AI );
						continue;
					}

					if( !offenseSuppressed && !defendingHome && (nearbyAllies >= 2 || friendPower >= 1200.0f) && unit->isAbleToAttack() )
					{
						Object *knownStruct = nullptr;
						Real bestStructSqr = challengeMatch ? sqr( 900.0f ) : sqr( 2500.0f );
						for( Object *enemy = TheGameLogic->getFirstObject(); enemy; enemy = enemy->getNextObject() )
						{
							if( enemy->isEffectivelyDead() || !enemy->isKindOf( KINDOF_STRUCTURE ) ||
								aiPlayer.m_player->getRelationship( enemy->getTeam() ) != ENEMIES || !maverickKnowsAbout( enemy, me ) )
								continue;
							const Real dSqr = sqr( enemy->getPosition()->x - pos->x ) + sqr( enemy->getPosition()->y - pos->y );
							if( dSqr < bestStructSqr &&
								unit->getAbleToAttackSpecificObject( ATTACK_NEW_TARGET, enemy, CMD_FROM_AI ) >= ATTACKRESULT_POSSIBLE_AFTER_MOVING )
							{
								bestStructSqr = dSqr;
								knownStruct = enemy;
							}
						}
						const Bool useFogPos = (knownStruct == nullptr && fogPressSent == 0 && m_maverickLastEnemyFrame > 0 &&
							(now - m_maverickLastEnemyFrame) <= (UnsignedInt)(60 * LOGICFRAMES_PER_SECOND));
						if( knownStruct != nullptr || useFogPos )
						{
							Coord3D pressPos = (knownStruct != nullptr) ? *knownStruct->getPosition() : m_maverickLastEnemyPos;
							Coord3D siegeStandoff = maverickComputeOffsetToward( pressPos, aiPlayer.m_baseCenter, 240.0f );
							if( maverickIsLongRangeSiege( unit ) )
							{
								if( knownStruct != nullptr && sqr( pos->x - pressPos.x ) + sqr( pos->y - pressPos.y ) <= sqr( maverickAttackRange( unit ) ) )
									ai->aiAttackObject( knownStruct, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
								else
								{
									ai->aiAttackMoveToPosition( &siegeStandoff, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
									if( knownStruct == nullptr )
										++fogPressSent;
								}
							}
							else if( knownStruct != nullptr )
								ai->aiAttackObject( knownStruct, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
							else
							{
								ai->aiAttackMoveToPosition( &pressPos, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
								++fogPressSent;
							}
							Int squadJoined = 0;
							for( Object *ally = TheGameLogic->getFirstObject(); ally && squadJoined < 5; ally = ally->getNextObject() )
							{
								if( ally == unit || ally->isEffectivelyDead() || ally->isContained() || ally->getControllingPlayer() != aiPlayer.m_player )
									continue;
								if( maverickInTeamArray( ally->getTeam(), assemblingTeams, numAssembling ) )
									continue;
								if( maverickIsProtectedScriptTeam( ally->getTeam() ) || maverickIsSleepingUnit( ally ) )
									continue;
								if( ally->isKindOf( KINDOF_STRUCTURE ) || ally->isKindOf( KINDOF_AIRCRAFT ) || ally->isKindOf( KINDOF_DOZER ) || ally->isKindOf( KINDOF_HARVESTER ) || maverickIsPureAASupport( ally ) )
									continue;
								if( ally->getID() == m_capturerID || ally->getID() == m_hijackerID || ally->getID() == m_scoutID[0] || ally->getID() == m_scoutID[1] )
									continue;
								AIUpdateInterface *aAI = ally->getAI();
								const BodyModuleInterface *aBody = ally->getBodyModule();
								const Real aMaxHp = (aBody != nullptr) ? aBody->getMaxHealth() : 0.0f;
								const Real aHp = (aBody != nullptr && aMaxHp > 0.0f) ? WWMath::Div_Safe( aBody->getHealth(), aMaxHp, 1.0f ) : 1.0f;
								if( aAI == nullptr || !aAI->isIdle() || aHp < 0.55f )
									continue;
								if( sqr( ally->getPosition()->x - pos->x ) + sqr( ally->getPosition()->y - pos->y ) > sqr( 450.0f ) )
									continue;
								if( maverickIsLongRangeSiege( ally ) )
								{
									if( knownStruct != nullptr && ally->isAbleToAttack() &&
										sqr( ally->getPosition()->x - pressPos.x ) + sqr( ally->getPosition()->y - pressPos.y ) <= sqr( maverickAttackRange( ally ) ) &&
										ally->getAbleToAttackSpecificObject( ATTACK_NEW_TARGET, knownStruct, CMD_FROM_AI ) >= ATTACKRESULT_POSSIBLE_AFTER_MOVING )
									{
										aAI->aiAttackObject( knownStruct, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
									}
									else
									{
										aAI->aiAttackMoveToPosition( &siegeStandoff, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
									}
									++squadJoined;
								}
								else if( knownStruct != nullptr )
								{
									if( ally->isAbleToAttack() &&
										ally->getAbleToAttackSpecificObject( ATTACK_NEW_TARGET, knownStruct, CMD_FROM_AI ) >= ATTACKRESULT_POSSIBLE_AFTER_MOVING )
									{
										aAI->aiAttackObject( knownStruct, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
										++squadJoined;
									}
								}
								else
								{
									aAI->aiAttackMoveToPosition( &pressPos, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
									++squadJoined;
								}
							}
							continue;
						}
					}
				}

				// Kite back to best safe adjacent influence cell only when badly outnumbered and damaged
				if( enemyThreat > friendPower * 2.0f && ai->isIdle() )
				{
					Coord3D back;
					if( hpRatio < 0.55f && maverickFindBestSafeStep( m_influence, *pos, aiPlayer.m_baseCenter, 120.0f, back ) )
					{
						ai->aiMoveToPosition( &back, CMD_FROM_AI );
					}
				}
			}
		}
	}

	// GeneralsX @feature fbraz3 01/12/2026 Coordinated early rush & 70/30 balanced attack waves keeping home defense reserve
	if( !offenseSuppressed && !defendingHome && now >= (UnsignedInt)(90 * LOGICFRAMES_PER_SECOND) &&
		(m_maverickLastRushFrame == 0 || now - m_maverickLastRushFrame >= (UnsignedInt)(75 * LOGICFRAMES_PER_SECOND)) )
	{
		Coord3D rushTarget;
		Bool hasRushTarget = FALSE;
		Real bestEcoSqr = 0.0f;
		Object *ecoTarget = nullptr;
		Real bestStructSqr = 0.0f;
		Object *structTarget = nullptr;
		for( Object *enemy = TheGameLogic->getFirstObject(); enemy; enemy = enemy->getNextObject() )
		{
			if( enemy->isEffectivelyDead() || aiPlayer.m_player->getRelationship( enemy->getTeam() ) != ENEMIES || !maverickKnowsAbout( enemy, me ) )
				continue;
			const Real d = sqr( enemy->getPosition()->x - aiPlayer.m_baseCenter.x ) + sqr( enemy->getPosition()->y - aiPlayer.m_baseCenter.y );
			if( enemy->isKindOf( KINDOF_CASH_GENERATOR ) || enemy->isKindOf( KINDOF_DOZER ) || enemy->isKindOf( KINDOF_HARVESTER ) )
			{
				if( ecoTarget == nullptr || d < bestEcoSqr )
				{
					ecoTarget = enemy;
					bestEcoSqr = d;
				}
			}
			else if( enemy->isKindOf( KINDOF_STRUCTURE ) )
			{
				if( structTarget == nullptr || d < bestStructSqr )
				{
					structTarget = enemy;
					bestStructSqr = d;
				}
			}
		}
		if( ecoTarget != nullptr )
		{
			rushTarget = *ecoTarget->getPosition();
			hasRushTarget = TRUE;
		}
		else if( structTarget != nullptr )
		{
			rushTarget = *structTarget->getPosition();
			hasRushTarget = TRUE;
		}
		else if( m_maverickLastEnemyFrame > 0 && (now - m_maverickLastEnemyFrame) <= (UnsignedInt)(90 * LOGICFRAMES_PER_SECOND) )
		{
			rushTarget = m_maverickLastEnemyPos;
			hasRushTarget = TRUE;
		}
		else
		{
			for( Int s = 0; s < MAX_PLAYER_COUNT; ++s )
			{
				Coord3D there;
				if( m_startOccupied[ s ] && maverickStartPositionLoc( s, &there ) )
				{
					rushTarget = there;
					hasRushTarget = TRUE;
					break;
				}
			}
		}

		if( hasRushTarget )
		{
			Object *availUnits[64];
			Real availDistHomeSqr[64];
			Int numAvail = 0;
			for( Object *ally = TheGameLogic->getFirstObject(); ally && numAvail < 64; ally = ally->getNextObject() )
			{
				if( ally->isEffectivelyDead() || ally->isContained() || ally->getControllingPlayer() != aiPlayer.m_player )
					continue;
				if( maverickInTeamArray( ally->getTeam(), assemblingTeams, numAssembling ) )
					continue;
				if( maverickIsProtectedScriptTeam( ally->getTeam() ) || maverickIsSleepingUnit( ally ) )
					continue;
				if( ally->isKindOf( KINDOF_STRUCTURE ) || ally->isKindOf( KINDOF_AIRCRAFT ) || ally->isKindOf( KINDOF_DOZER ) || ally->isKindOf( KINDOF_HARVESTER ) )
					continue;
				if( maverickIsPureAASupport( ally ) || !ally->isKindOf( KINDOF_CAN_ATTACK ) )
					continue;
				if( ally->getID() == m_capturerID || ally->getID() == m_hijackerID || ally->getID() == m_scoutID[0] || ally->getID() == m_scoutID[1] )
					continue;
				AIUpdateInterface *aAI = ally->getAI();
				if( aAI == nullptr || !aAI->isIdle() )
					continue;
				const BodyModuleInterface *aBody = ally->getBodyModule();
				const Real aMaxHp = (aBody != nullptr) ? aBody->getMaxHealth() : 0.0f;
				const Real aHp = (aBody != nullptr && aMaxHp > 0.0f) ? WWMath::Div_Safe( aBody->getHealth(), aMaxHp, 1.0f ) : 1.0f;
				if( aHp < 0.70f )
					continue;
				Bool guardingExposedSupply = FALSE;
				for( Int s = 0; s < numExposedSupplies; ++s )
				{
					if( sqr( ally->getPosition()->x - exposedSupplies[ s ].x ) + sqr( ally->getPosition()->y - exposedSupplies[ s ].y ) <= sqr( 360.0f ) )
					{
						guardingExposedSupply = TRUE;
						break;
					}
				}
				if( guardingExposedSupply )
					continue;

				availUnits[ numAvail ] = ally;
				availDistHomeSqr[ numAvail ] = sqr( ally->getPosition()->x - aiPlayer.m_baseCenter.x ) + sqr( ally->getPosition()->y - aiPlayer.m_baseCenter.y );
				++numAvail;
			}

			const Bool earlyRush = !challengeMatch && (now < (UnsignedInt)(300 * LOGICFRAMES_PER_SECOND));
			const Int minWave = earlyRush ? 3 : 5;
			const Int reserveCount = earlyRush ? ((numAvail >= 4) ? 1 : 0) : std::max<Int>( 2, (numAvail * 3) / 10 );
			if( numAvail - reserveCount >= minWave )
			{
				for( Int i = 1; i < numAvail; ++i )
				{
					Object *keyObj = availUnits[ i ];
					Real keyDist = availDistHomeSqr[ i ];
					Int j = i - 1;
					while( j >= 0 && availDistHomeSqr[ j ] > keyDist )
					{
						availUnits[ j + 1 ] = availUnits[ j ];
						availDistHomeSqr[ j + 1 ] = availDistHomeSqr[ j ];
						--j;
					}
					availUnits[ j + 1 ] = keyObj;
					availDistHomeSqr[ j + 1 ] = keyDist;
				}
				// GeneralsX @bugfix fbraz3 19/12/2026 Cap Challenge wave size so Boss Generals do not throw entire pre-placed army at once
				Int launchStart = reserveCount;
				if( challengeMatch )
				{
					const Int maxChallengeWave = (now < m_challengeOffenseReadyFrame + (UnsignedInt)(180 * LOGICFRAMES_PER_SECOND)) ? 8 : 16;
					if( numAvail - launchStart > maxChallengeWave )
						launchStart = numAvail - maxChallengeWave;
				}
				Coord3D waveMoveTarget = rushTarget;
				const Real directDx = rushTarget.x - aiPlayer.m_baseCenter.x;
				const Real directDy = rushTarget.y - aiPlayer.m_baseCenter.y;
				const Real directDist = WWMath::Sqrtf( directDx * directDx + directDy * directDy );
				const Int launchCount = numAvail - launchStart;
				Real sumWaveDistSqr = 0.0f;
				for( Int i = launchStart; i < numAvail; ++i )
				{
					const Coord3D *uPos = availUnits[ i ]->getPosition();
					sumWaveDistSqr += sqr( uPos->x - rushTarget.x ) + sqr( uPos->y - rushTarget.y );
				}
				const Real avgWaveDistSqr = WWMath::Div_Safe( sumWaveDistSqr, (Real)launchCount, 0.0f );
				Coord3D mid;
				mid.x = (aiPlayer.m_baseCenter.x + rushTarget.x) * 0.5f;
				mid.y = (aiPlayer.m_baseCenter.y + rushTarget.y) * 0.5f;
				mid.z = TheTerrainLogic->getGroundHeight( mid.x, mid.y );

				if( directDist > 900.0f && avgWaveDistSqr > sqr( 900.0f ) && (earlyRush || m_influence.enemyAt( mid.x, mid.y ) > 0.0f) )
				{
					const Real perpX = -WWMath::Div_Safe( directDy, directDist, 0.0f );
					const Real perpY = WWMath::Div_Safe( directDx, directDist, 0.0f );
					const Real lat = std::min<Real>( 700.0f, directDist * 0.35f );
					Region3D extent;
					TheTerrainLogic->getExtent( &extent );
					const Real minX = extent.lo.x + 120.0f;
					const Real maxX = std::max<Real>( minX, extent.hi.x - 120.0f );
					const Real minY = extent.lo.y + 120.0f;
					const Real maxY = std::max<Real>( minY, extent.hi.y - 120.0f );

					Coord3D leftFlank;
					leftFlank.x = std::clamp( mid.x + perpX * lat, minX, maxX );
					leftFlank.y = std::clamp( mid.y + perpY * lat, minY, maxY );
					leftFlank.z = TheTerrainLogic->getGroundHeight( leftFlank.x, leftFlank.y );

					Coord3D rightFlank;
					rightFlank.x = std::clamp( mid.x - perpX * lat, minX, maxX );
					rightFlank.y = std::clamp( mid.y - perpY * lat, minY, maxY );
					rightFlank.z = TheTerrainLogic->getGroundHeight( rightFlank.x, rightFlank.y );

					const Real leftThreat = m_influence.enemyAt( leftFlank.x, leftFlank.y );
					const Real rightThreat = m_influence.enemyAt( rightFlank.x, rightFlank.y );
					if( WWMath::Fabs( leftThreat - rightThreat ) <= 1.0f )
						waveMoveTarget = (((now / (UnsignedInt)(75 * LOGICFRAMES_PER_SECOND)) % 2) == 0) ? leftFlank : rightFlank;
					else
						waveMoveTarget = (leftThreat < rightThreat) ? leftFlank : rightFlank;
				}

				Coord3D waveSiegePos = maverickComputeOffsetToward( waveMoveTarget, aiPlayer.m_baseCenter, 260.0f );
				for( Int i = launchStart; i < numAvail; ++i )
				{
					const Coord3D *dest = maverickIsLongRangeSiege( availUnits[ i ] ) ? &waveSiegePos : &waveMoveTarget;
					availUnits[ i ]->getAI()->aiAttackMoveToPosition( dest, NO_MAX_SHOTS_LIMIT, CMD_FROM_AI );
				}
				m_maverickLastRushFrame = now;
			}
		}
	}
}

void MaverickAIStrategy::doRetreats( AIPlayer &aiPlayer )
{
	if( aiPlayer.m_player == nullptr || !aiPlayer.m_player->isPlayableSide() || !aiPlayer.m_baseCenterSet )
		return;

	if( --m_retreatTimer > 0 )
		return;
	m_retreatTimer = 2 * LOGICFRAMES_PER_SECOND;

	if( !m_influence.isBuilt() )
		rebuildInfluence( aiPlayer );

	const Real homeRadiusSqr = sqr( aiPlayer.m_baseRadius * 1.3f );
	const Bool baseUnderAttack = m_influence.enemyAt( aiPlayer.m_baseCenter.x, aiPlayer.m_baseCenter.y ) > m_influence.friendAt( aiPlayer.m_baseCenter.x, aiPlayer.m_baseCenter.y ) * 0.5f;

	// GeneralsX @feature fbraz3 01/12/2026 Garrison empty defensive bunkers/firebases near base
	for( Object *emptyGarrison = TheGameLogic->getFirstObject(); emptyGarrison; emptyGarrison = emptyGarrison->getNextObject() )
	{
		if( emptyGarrison->isEffectivelyDead() || emptyGarrison->getControllingPlayer() != aiPlayer.m_player )
			continue;
		if( !emptyGarrison->isKindOf( KINDOF_STRUCTURE ) || emptyGarrison->testStatus( OBJECT_STATUS_UNDER_CONSTRUCTION ) || emptyGarrison->testStatus( OBJECT_STATUS_SOLD ) )
			continue;
		ContainModuleInterface *contain = emptyGarrison->getContain();
		if( contain == nullptr || contain->isTunnelContain() || contain->getContainMax() <= 0 || contain->getContainCount() > 0 )
			continue;
		if( sqr( emptyGarrison->getPosition()->x - aiPlayer.m_baseCenter.x ) + sqr( emptyGarrison->getPosition()->y - aiPlayer.m_baseCenter.y ) > homeRadiusSqr )
			continue;

		Object *bestInf = nullptr;
		Real bestInfSqr = sqr( 450.0f );
		for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
		{
			if( obj->isEffectivelyDead() || obj->isContained() || obj->getControllingPlayer() != aiPlayer.m_player )
				continue;
			if( !obj->isKindOf( KINDOF_INFANTRY ) || obj->isKindOf( KINDOF_DOZER ) )
				continue;
			if( obj->getID() == m_capturerID || obj->getID() == m_hijackerID || obj->getID() == m_scoutID[0] || obj->getID() == m_scoutID[1] )
				continue;
			AIUpdateInterface *infAI = obj->getAI();
			if( infAI == nullptr || !infAI->isIdle() || (infAI->getMoodMatrixValue() & MM_Mood_Sleep) != 0 || !contain->isValidContainerFor( obj, TRUE ) )
				continue;
			const Real d = sqr( obj->getPosition()->x - emptyGarrison->getPosition()->x ) + sqr( obj->getPosition()->y - emptyGarrison->getPosition()->y );
			if( d < bestInfSqr )
			{
				bestInf = obj;
				bestInfSqr = d;
			}
		}
		if( bestInf != nullptr )
		{
			bestInf->getAI()->aiEnter( emptyGarrison, CMD_FROM_AI );
			break;
		}
	}

	// GeneralsX @feature fbraz3 01/12/2026 Mod-safe support-aware retreat routing (Tunnel, Speaker/AutoHeal, War Factory)
	for( Player::PlayerTeamList::const_iterator t = aiPlayer.m_player->getPlayerTeams()->begin(); t != aiPlayer.m_player->getPlayerTeams()->end(); ++t )
	{
		const TeamTemplateInfo *info = (*t)->getTemplateInfo();
		if( info && (info->m_isBaseDefense || info->m_isPerimeterDefense) )
			continue;

		for( DLINK_ITERATOR<Team> iter = (*t)->iterate_TeamInstanceList(); !iter.done(); iter.advance() )
		{
			Team *team = iter.cur();
			if( team == nullptr )
				continue;

			for( DLINK_ITERATOR<Object> objIter = team->iterate_TeamMemberList(); !objIter.done(); objIter.advance() )
			{
				Object *unit = objIter.cur();
				if( unit == nullptr || unit->isEffectivelyDead() || unit->isContained() )
					continue;
				if( unit->isKindOf( KINDOF_STRUCTURE ) || unit->isKindOf( KINDOF_DOZER ) || unit->isKindOf( KINDOF_HARVESTER ) || unit->isKindOf( KINDOF_AIRCRAFT ) )
					continue;
				if( unit->getID() == m_capturerID || unit->getID() == m_hijackerID )
					continue;
				AIUpdateInterface *ai = unit->getAI();
				BodyModuleInterface *body = unit->getBodyModule();
				if( ai == nullptr || body == nullptr )
					continue;
				if( (ai->getMoodMatrixValue() & MM_Mood_Sleep) != 0 )
					continue;

				const Real maxHp = body->getMaxHealth();
				if( maxHp <= 0.0f )
					continue;
				const Real hpRatio = WWMath::Div_Safe( body->getHealth(), maxHp, 1.0f );
				const Coord3D *pos = unit->getPosition();

				// Heal-hold hysteresis: keep wounded units resting near a safe healing hub until 70% HP
				if( hpRatio < 0.70f && !baseUnderAttack && m_influence.enemyAt( pos->x, pos->y ) <= 0.0f )
				{
					Bool nearSafeHealer = FALSE;
					for( Object *hub = TheGameLogic->getFirstObject(); hub; hub = hub->getNextObject() )
					{
						if( hub == unit || !maverickIsSafeHub( hub, m_influence ) )
							continue;
						const Relationship rel = aiPlayer.m_player->getRelationship( hub->getTeam() );
						if( hub->getControllingPlayer() != aiPlayer.m_player && rel != ALLIES )
							continue;
						const Real distSqr = sqr( hub->getPosition()->x - pos->x ) + sqr( hub->getPosition()->y - pos->y );
						Bool inHealRange = FALSE;
						if( maverickCanAutoHealUnit( hub, unit ) )
						{
							static const NameKeyType key_AutoHealBehavior = NAMEKEY( "AutoHealBehavior" );
							const AutoHealBehavior *ahb = (const AutoHealBehavior *)hub->findUpdateModule( key_AutoHealBehavior );
							if( ahb && ahb->getHealModuleData() && distSqr <= sqr( ahb->getHealModuleData()->m_radius ) )
								inHealRange = TRUE;
						}
						if( !inHealRange && maverickHasPropagandaBehavior( hub ) )
						{
							static const NameKeyType key_PropagandaTowerBehavior = NAMEKEY( "PropagandaTowerBehavior" );
							const PropagandaTowerBehavior *ptb = (const PropagandaTowerBehavior *)hub->findUpdateModule( key_PropagandaTowerBehavior );
							if( ptb && ptb->getPropagandaModuleData() && distSqr <= sqr( ptb->getPropagandaModuleData()->m_scanRadius ) )
								inHealRange = TRUE;
						}
						if( !inHealRange && (hub->getControllingPlayer() == aiPlayer.m_player) && unit->isKindOf( KINDOF_VEHICLE ) &&
							(hub->isKindOf( KINDOF_FS_WARFACTORY ) || hub->isKindOf( KINDOF_REPAIR_PAD )) &&
							distSqr <= sqr( 160.0f ) )
						{
							inHealRange = TRUE;
						}
						if( inHealRange )
						{
							nearSafeHealer = TRUE;
							break;
						}
					}
					if( nearSafeHealer )
					{
						if( ai->isMoving() )
							ai->aiIdle( CMD_FROM_AI );
						continue;
					}
				}

				if( sqr( pos->x - aiPlayer.m_baseCenter.x ) + sqr( pos->y - aiPlayer.m_baseCenter.y ) <= homeRadiusSqr )
					continue;

				const Bool isVeteran = unit->getVeterancyLevel() >= LEVEL_VETERAN;
				const Bool outnumbered = m_influence.enemyAt( pos->x, pos->y ) > m_influence.friendAt( pos->x, pos->y ) * 1.5f;

				if( (isVeteran && hpRatio < 0.35f) || (outnumbered && hpRatio < 0.25f) )
				{
					Object *bestTunnel = nullptr;
					Real bestTunnelSqr = 0.0f;
					Object *bestHeal = nullptr;
					Real bestHealSqr = 0.0f;
					Object *bestFactory = nullptr;
					Real bestFactorySqr = 0.0f;

					for( Object *hub = TheGameLogic->getFirstObject(); hub; hub = hub->getNextObject() )
					{
						if( hub == unit || !maverickIsSafeHub( hub, m_influence ) )
							continue;
						const Bool mine = (hub->getControllingPlayer() == aiPlayer.m_player);
						const Relationship rel = aiPlayer.m_player->getRelationship( hub->getTeam() );
						if( !mine && rel != ALLIES )
							continue;

						const Real d = sqr( hub->getPosition()->x - pos->x ) + sqr( hub->getPosition()->y - pos->y );
						if( mine && hub->isKindOf( KINDOF_STRUCTURE ) && hub->getContain() && hub->getContain()->isTunnelContain() &&
							hub->getContain()->isValidContainerFor( unit, TRUE ) )
						{
							if( bestTunnel == nullptr || d < bestTunnelSqr )
							{
								bestTunnel = hub;
								bestTunnelSqr = d;
							}
						}
						else if( maverickHasPropagandaBehavior( hub ) || maverickCanAutoHealUnit( hub, unit ) )
						{
							if( bestHeal == nullptr || d < bestHealSqr )
							{
								bestHeal = hub;
								bestHealSqr = d;
							}
						}
						else if( mine && unit->isKindOf( KINDOF_VEHICLE ) && (hub->isKindOf( KINDOF_FS_WARFACTORY ) || hub->isKindOf( KINDOF_REPAIR_PAD )) )
						{
							if( bestFactory == nullptr || d < bestFactorySqr )
							{
								bestFactory = hub;
								bestFactorySqr = d;
							}
						}
					}

					if( bestTunnel != nullptr )
						ai->aiEnter( bestTunnel, CMD_FROM_AI );
					else if( bestHeal != nullptr )
						ai->aiMoveToPosition( bestHeal->getPosition(), CMD_FROM_AI );
					else if( bestFactory != nullptr )
						ai->aiMoveToPosition( bestFactory->getPosition(), CMD_FROM_AI );
					else
						ai->aiMoveToPosition( &aiPlayer.m_baseCenter, CMD_FROM_AI );
				}
			}
		}
	}
}

const ThingTemplate *MaverickAIStrategy::cheapestCapturerTemplate( AIPlayer &aiPlayer )
{
	if( TheControlBar == nullptr )
		return nullptr;

	const ThingTemplate *best = nullptr;
	Int bestCost = 0;
	for( const ThingTemplate *t = TheThingFactory->firstTemplate(); t; t = t->friend_getNextTemplate() )
	{
		if( !t->isKindOf( KINDOF_INFANTRY ) || t->isKindOf( KINDOF_DOZER ) || !aiPlayer.m_player->canBuild( t ) )
			continue;
		const Int cost = t->calcCostToBuild( aiPlayer.m_player );
		if( cost <= 0 || (best != nullptr && cost >= bestCost) )
			continue;
		const CommandSet *set = TheControlBar->findCommandSet( t->friend_getCommandSetString() );
		if( set == nullptr )
			continue;
		Bool canCapture = FALSE;
		for( Int i = 0; i < MAX_COMMANDS_PER_SET; ++i )
		{
			const CommandButton *button = set->getCommandButton( i );
			if( button == nullptr || button->getCommandType() != GUI_COMMAND_SPECIAL_POWER )
				continue;
			const SpecialPowerTemplate *power = button->getSpecialPowerTemplate();
			if( power && power->getSpecialPowerType() == SPECIAL_INFANTRY_CAPTURE_BUILDING )
			{
				canCapture = TRUE;
				break;
			}
		}
		if( canCapture && findMaverickUnitFactory( aiPlayer, t ) != nullptr )
		{
			best = t;
			bestCost = cost;
		}
	}
	return best;
}

void MaverickAIStrategy::doCapture( AIPlayer &aiPlayer )
{
	if( aiPlayer.m_player == nullptr || !aiPlayer.m_player->isPlayableSide() || !aiPlayer.m_baseCenterSet )
		return;

	if( --m_captureTimer > 0 )
		return;
	m_captureTimer = 5 * LOGICFRAMES_PER_SECOND;

	Object *capturer = TheGameLogic->findObjectByID( m_capturerID );
	if( capturer && (capturer->isEffectivelyDead() || capturer->getControllingPlayer() != aiPlayer.m_player) )
		capturer = nullptr;
	if( capturer == nullptr )
	{
		m_capturerID = INVALID_ID;
		Team *defTeam = aiPlayer.m_player->getDefaultTeam();
		if( defTeam )
		{
			for( DLINK_ITERATOR<Object> iter = defTeam->iterate_TeamMemberList(); !iter.done(); iter.advance() )
			{
				Object *obj = iter.cur();
				if( obj && !obj->isEffectivelyDead() && obj->getAI() &&
					obj->findSpecialPowerModuleInterface( SPECIAL_INFANTRY_CAPTURE_BUILDING ) != nullptr )
				{
					if( maverickIsSleepingUnit( obj ) )
						continue;
					capturer = obj;
					m_capturerID = obj->getID();
					break;
				}
			}
		}
	}

	// Find nearest visible neutral tech building
	const Int me = aiPlayer.m_player->getPlayerIndex();
	Object *target = nullptr;
	Real bestDistSqr = 0.0f;
	for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
	{
		if( obj->isEffectivelyDead() || !obj->isKindOf( KINDOF_TECH_BUILDING ) || obj->isKindOf( KINDOF_IMMUNE_TO_CAPTURE ) )
			continue;
		if( aiPlayer.m_player->getRelationship( obj->getTeam() ) == ALLIES || obj->getControllingPlayer() == aiPlayer.m_player )
			continue;
		if( !maverickKnowsAbout( obj, me ) )
			continue;
		const Real d = sqr( obj->getPosition()->x - aiPlayer.m_baseCenter.x ) + sqr( obj->getPosition()->y - aiPlayer.m_baseCenter.y );
		if( target == nullptr || d < bestDistSqr )
		{
			target = obj;
			bestDistSqr = d;
		}
	}

	if( target == nullptr )
		return;

	if( capturer == nullptr )
	{
		if( !scoutInQueue( aiPlayer ) )
		{
			Bool canBuildUnits = aiPlayer.m_player->getCanBuildUnits();
			aiPlayer.m_player->setCanBuildUnits( true );
			const ThingTemplate *tmpl = cheapestCapturerTemplate( aiPlayer );
			if( tmpl && aiPlayer.m_player->getMoney()->countMoney() >= 2 * (UnsignedInt)tmpl->calcCostToBuild( aiPlayer.m_player ) )
			{
				queueMaverickDefaultTeamUnit( aiPlayer, tmpl );
			}
			aiPlayer.m_player->setCanBuildUnits( canBuildUnits );
		}
		return;
	}

	AIUpdateInterface *ai = capturer->getAI();
	if( ai == nullptr || !ai->isIdle() || capturer->testStatus( OBJECT_STATUS_IS_USING_ABILITY ) )
		return;

	static const AsciiString captureUpgradeName( "Upgrade_InfantryCaptureBuilding" );
	const UpgradeTemplate *captureUpgrade = TheUpgradeCenter->findUpgrade( captureUpgradeName );
	SpecialPowerModuleInterface *mod = capturer->findSpecialPowerModuleInterface( SPECIAL_INFANTRY_CAPTURE_BUILDING );
	if( mod && captureUpgrade && mod->getPercentReady() < 1.0f && !aiPlayer.m_player->hasUpgradeComplete( captureUpgrade ) )
	{
		aiPlayer.buildUpgrade( captureUpgradeName );
		return;
	}

	if( mod && TheActionManager->canCaptureBuilding( capturer, target, CMD_FROM_AI ) )
		mod->doSpecialPowerAtObject( target, 0 );
	else
		ai->aiMoveToObject( target, CMD_FROM_AI );
}

void MaverickAIStrategy::doHijack( AIPlayer &aiPlayer )
{
	if( aiPlayer.m_player == nullptr || !aiPlayer.m_player->isPlayableSide() || !aiPlayer.m_baseCenterSet )
		return;

	if( --m_hijackTimer > 0 )
		return;
	m_hijackTimer = 5 * LOGICFRAMES_PER_SECOND;

	Object *thief = TheGameLogic->findObjectByID( m_hijackerID );
	if( thief && (thief->isEffectivelyDead() || thief->getControllingPlayer() != aiPlayer.m_player) )
		thief = nullptr;
	if( thief == nullptr )
	{
		m_hijackerID = INVALID_ID;
		Team *defTeam = aiPlayer.m_player->getDefaultTeam();
		if( defTeam )
		{
			for( DLINK_ITERATOR<Object> iter = defTeam->iterate_TeamMemberList(); !iter.done(); iter.advance() )
			{
				Object *obj = iter.cur();
				if( obj && !obj->isEffectivelyDead() && obj->getAI() && obj->isKindOf( KINDOF_INFANTRY ) &&
					strstr( obj->getTemplate()->getName().str(), "Hijacker" ) != nullptr )
				{
					if( maverickIsSleepingUnit( obj ) )
						continue;
					thief = obj;
					m_hijackerID = obj->getID();
					break;
				}
			}
		}
	}

	if( thief == nullptr )
		return;

	AIUpdateInterface *ai = thief->getAI();
	if( ai == nullptr || !ai->isIdle() )
		return;

	const Int me = aiPlayer.m_player->getPlayerIndex();
	const Coord3D *from = thief->getPosition();
	const Real reachSqr = sqr( 900.0f );
	Object *target = nullptr;
	Real bestDistSqr = 0.0f;

	for( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
	{
		if( obj->isEffectivelyDead() || !obj->isKindOf( KINDOF_VEHICLE ) || obj->isKindOf( KINDOF_AIRCRAFT ) )
			continue;
		if( aiPlayer.m_player->getRelationship( obj->getTeam() ) != ENEMIES )
			continue;
		if( !maverickKnowsAbout( obj, me ) )
			continue;
		const Real d = sqr( obj->getPosition()->x - from->x ) + sqr( obj->getPosition()->y - from->y );
		if( d > reachSqr )
			continue;
		if( TheActionManager->canHijackVehicle( thief, obj, CMD_FROM_AI ) && (target == nullptr || d < bestDistSqr) )
		{
			target = obj;
			bestDistSqr = d;
		}
	}

	if( target != nullptr )
		ai->aiEnter( target, CMD_FROM_AI );
}
struct MaverickSurrenderTally
{
	Int64 value;
	Int builders;
};

static void tallyMaverickSurrender( Object *obj, void *userData )
{
	if (!obj || obj->isEffectivelyDead())
		return;
	MaverickSurrenderTally *tally = (MaverickSurrenderTally *)userData;
	tally->value += obj->getTemplate()->friend_getBuildCost();
	if (obj->isKindOf(KINDOF_DOZER))
		++tally->builders;
}

static Int64 bankForMaverickSurrender( Player *player )
{
	const Money *money = player->getMoney();
	return money->countMoney();
}

static Bool isMaverickHopeless( Player *player )
{
	MaverickSurrenderTally mine = { 0, 0 };
	player->iterateObjects(tallyMaverickSurrender, &mine);
	mine.value += bankForMaverickSurrender(player);

	Int64 strongestEnemy = 0;
	for (Int i = 0; i < ThePlayerList->getPlayerCount(); ++i)
	{
		Player *other = ThePlayerList->getNthPlayer(i);
		if (other == player || !other->isPlayableSide() || other->isPlayerObserver())
			continue;
		if (player->getRelationship(other->getDefaultTeam()) != ENEMIES)
			continue;
		if (TheVictoryConditions->hasSinglePlayerBeenDefeated(other))
			continue;
		MaverickSurrenderTally theirs = { 0, 0 };
		other->iterateObjects(tallyMaverickSurrender, &theirs);
		theirs.value += bankForMaverickSurrender(other);
		if (theirs.value > strongestEnemy)
			strongestEnemy = theirs.value;
	}

	const Bool cannotRebuild = !player->hasAnyBuildFacility() && mine.builders == 0 && mine.value < strongestEnemy;
	const Bool outweighed = mine.value * 100 < strongestEnemy * 8;
	return cannotRebuild || outweighed;
}

//----------------------------------------------------------------------------------------------------------
/**
 * GeneralsX @feature fbraz3 25/11/2026 Maverick Army types GG and surrenders when hopeless in multiplayer,
 * handing remaining funds to a living ally (adapted from CnCGeneralsZH-Reforged).
 */
void MaverickAIStrategy::doSurrender( AISkirmishPlayer &skirmish )
{
	if (skirmish.m_player->isPlayerDead())
		return;

	const UnsignedInt now = TheGameLogic->getFrame();
	if (m_surrenderFrame != 0)
	{
		if (now >= m_surrenderFrame)
		{
			if (!isMaverickHopeless(skirmish.m_player))
			{
				m_hopelessSinceFrame = 0;
				m_surrenderFrame = 0;
				return;
			}
			// Transfer remaining funds to a living ally before surrendering
			const UnsignedInt cash = skirmish.m_player->getMoney()->countMoney();
			if (cash > 0)
			{
				for (Int i = 0; i < ThePlayerList->getPlayerCount(); ++i)
				{
					Player *other = ThePlayerList->getNthPlayer(i);
					if (other != skirmish.m_player && other->isPlayableSide() && !other->isPlayerDead() &&
						skirmish.m_player->getRelationship(other->getDefaultTeam()) == ALLIES)
					{
						skirmish.m_player->getMoney()->withdraw(cash);
						other->getMoney()->deposit(cash);
						break;
					}
				}
			}
			skirmish.m_player->killPlayer();
		}
		return;
	}

	const UnsignedInt CHECK_FRAMES = 5 * LOGICFRAMES_PER_SECOND;
	if ((now + 7 * (UnsignedInt)skirmish.m_player->getPlayerIndex()) % CHECK_FRAMES != 0)
		return;
	if (!TheRecorder->isMultiplayer() || !skirmish.m_player->isPlayableSide())
		return;

	const UnsignedInt EARLIEST_FRAMES = 10 * 60 * LOGICFRAMES_PER_SECOND;
	if (now < EARLIEST_FRAMES)
		return;

	if (!isMaverickHopeless(skirmish.m_player))
	{
		m_hopelessSinceFrame = 0;
		return;
	}
	if (m_hopelessSinceFrame == 0)
	{
		m_hopelessSinceFrame = now;
		return;
	}
	if (now - m_hopelessSinceFrame < 60 * LOGICFRAMES_PER_SECOND)
		return;

	UnicodeString ggMsg;
	ggMsg.format(L"%s: GG", skirmish.m_player->getPlayerDisplayName().str());
	TheInGameUI->message(ggMsg);
	m_surrenderFrame = now + 2 * LOGICFRAMES_PER_SECOND;
}

static IAIStrategy *createMaverickStrategy()
{
	return new MaverickAIStrategy();
}

const AIStrategyDescriptor &getMaverickDescriptor()
{
	static const AIStrategyDescriptor kDescriptor = {
		AIStrategyType::Maverick,
		"maverick",
		L"Maverick Army",
		L"Maverick",
		SLOT_MAVERICK_AI,
		'X',
		TRUE,
		TRUE,
		TRUE,
		TRUE,
		TRUE,
		&createMaverickStrategy
	};
	return kDescriptor;
}

} // namespace AI
} // namespace GeneralsX
