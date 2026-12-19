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

// GeneralsX @refactor fbraz3 17/12/2026 Factory and descriptor registry for modular AI strategies

#include "PreRTS.h"
#include <cstdint>
#include <cstring>
#include "Common/GameType.h"
#include "Common/UnicodeString.h"
#include "Common/Xfer.h"
#include "GameClient/GadgetComboBox.h"
#include "GeneralsX/AI/AIInfluenceMap.h"
#include "GeneralsX/AI/AIStrategyFactory.h"
#include "GeneralsX/AI/AIStrategyRegistry.h"
#include "GeneralsX/AI/Maverick/MaverickAIStrategy.h"

namespace GeneralsX
{
namespace AI
{

const AIStrategyDescriptor *const *getRegisteredAIStrategies( Int &outCount )
{
	static const AIStrategyDescriptor *const kStrategies[] = {
		&getMaverickDescriptor(),
	};
	outCount = (Int)(sizeof( kStrategies ) / sizeof( kStrategies[0] ));
	return kStrategies;
}

const AIStrategyDescriptor *findAIStrategyByType( AIStrategyType type )
{
	Int count = 0;
	const AIStrategyDescriptor *const *list = getRegisteredAIStrategies( count );
	for( Int i = 0; i < count; ++i )
	{
		if( list[i] && list[i]->type == type )
			return list[i];
	}
	return nullptr;
}

const AIStrategyDescriptor *findAIStrategyById( const char *id )
{
	if( id == nullptr || id[0] == '\0' )
		return nullptr;
	Int count = 0;
	const AIStrategyDescriptor *const *list = getRegisteredAIStrategies( count );
	for( Int i = 0; i < count; ++i )
	{
		if( list[i] && list[i]->id && strcmp( list[i]->id, id ) == 0 )
			return list[i];
	}
	return nullptr;
}

const AIStrategyDescriptor *findAIStrategyBySlotState( Int slotState )
{
	if( slotState == kNoAISlotState )
		return nullptr;
	Int count = 0;
	const AIStrategyDescriptor *const *list = getRegisteredAIStrategies( count );
	for( Int i = 0; i < count; ++i )
	{
		if( list[i] && list[i]->slotState != kNoAISlotState && list[i]->slotState == slotState )
			return list[i];
	}
	return nullptr;
}

const AIStrategyDescriptor *findAIStrategyByWireCode( char wireCode )
{
	if( wireCode == '\0' )
		return nullptr;
	Int count = 0;
	const AIStrategyDescriptor *const *list = getRegisteredAIStrategies( count );
	for( Int i = 0; i < count; ++i )
	{
		if( list[i] && list[i]->wireCode == wireCode )
			return list[i];
	}
	return nullptr;
}

Bool isAIStrategyEnabledForMode( const AIStrategyDescriptor &desc, AIGameMode mode )
{
	switch( mode )
	{
		case AIGameMode::Skirmish:  return desc.skirmishEnabled;
		case AIGameMode::LAN:       return desc.lanEnabled;
		case AIGameMode::Online:    return desc.onlineEnabled;
		case AIGameMode::Challenge: return desc.challengeEnabled;
		default:                    return FALSE;
	}
}

Bool isCustomAISlotState( Int slotState )
{
	return findAIStrategyBySlotState( slotState ) != nullptr;
}

void populateAIStrategyComboBox( GameWindow *comboBox, Color textColor, AIGameMode mode )
{
	if( comboBox == nullptr )
		return;
	Int count = 0;
	const AIStrategyDescriptor *const *list = getRegisteredAIStrategies( count );
	for( Int i = 0; i < count; ++i )
	{
		const AIStrategyDescriptor *desc = list[i];
		if( desc == nullptr || desc->slotState == kNoAISlotState || !isAIStrategyEnabledForMode( *desc, mode ) || desc->displayName == nullptr )
			continue;
		const Int idx = GadgetComboBoxAddEntry( comboBox, UnicodeString( desc->displayName ), textColor );
		if( idx >= 0 )
		{
			GadgetComboBoxSetItemData( comboBox, idx, (void *)(intptr_t)desc->slotState );
		}
	}
}

IAIStrategy *createStrategy( AIStrategyType type )
{
	if( type == AIStrategyType::Retail )
		return nullptr;
	if( const AIStrategyDescriptor *desc = findAIStrategyByType( type ) )
	{
		if( desc->create )
			return desc->create();
	}
	return nullptr;
}

void xferDefaultPlayerState( Xfer *xfer, XferVersion version )
{
	if( version >= 2 )
	{
		Int scoutTimer = 1;
		UnsignedInt startIntelFrame = 0;
		Int expansionTimer = 60 * LOGICFRAMES_PER_SECOND;
		ObjectID capturerID = INVALID_ID;
		ObjectID hijackerID = INVALID_ID;
		Int tacticsTimer = LOGICFRAMES_PER_SECOND / 2;
		Int retreatTimer = 2 * LOGICFRAMES_PER_SECOND;
		Int captureTimer = 5 * LOGICFRAMES_PER_SECOND;
		Int hijackTimer = 5 * LOGICFRAMES_PER_SECOND;

		xfer->xferInt( &scoutTimer );
		xfer->xferUnsignedInt( &startIntelFrame );
		xfer->xferInt( &expansionTimer );
		xfer->xferObjectID( &capturerID );
		xfer->xferObjectID( &hijackerID );
		xfer->xferInt( &tacticsTimer );
		xfer->xferInt( &retreatTimer );
		xfer->xferInt( &captureTimer );
		xfer->xferInt( &hijackTimer );

		for( Int s = 0; s < MaverickAIStrategy::MAX_AI_SCOUTS; ++s )
		{
			ObjectID scoutID = INVALID_ID;
			Int scoutTargetFor = -1;
			xfer->xferObjectID( &scoutID );
			xfer->xferInt( &scoutTargetFor );
		}
		for( Int p = 0; p < MAX_PLAYER_COUNT; ++p )
		{
			UnsignedInt scoutSeenFrame = 0;
			Bool startChecked = FALSE;
			Bool startOccupied = FALSE;
			Int playerStartNdx = -1;
			xfer->xferUnsignedInt( &scoutSeenFrame );
			xfer->xferBool( &startChecked );
			xfer->xferBool( &startOccupied );
			xfer->xferInt( &playerStartNdx );
		}

		AIInfluenceMap influence;
		influence.xfer( xfer );
	}
	if( version >= 3 )
	{
		Coord3D lastEnemyPos;
		lastEnemyPos.zero();
		UnsignedInt lastEnemyFrame = 0;
		UnsignedInt lastRushFrame = 0;
		xfer->xferCoord3D( &lastEnemyPos );
		xfer->xferUnsignedInt( &lastEnemyFrame );
		xfer->xferUnsignedInt( &lastRushFrame );
	}
	// GeneralsX @bugfix fbraz3 19/12/2026 Keep default xfer layout in lockstep with Maverick V5 state
	if( version >= 5 )
	{
		UnsignedInt challengeOffenseReadyFrame = 0;
		xfer->xferUnsignedInt( &challengeOffenseReadyFrame );
	}
}

void xferDefaultSkirmishState( Xfer *xfer, XferVersion version )
{
	if( version >= 2 )
	{
		UnsignedInt hopelessSinceFrame = 0;
		UnsignedInt surrenderFrame = 0;
		xfer->xferUnsignedInt( &hopelessSinceFrame );
		xfer->xferUnsignedInt( &surrenderFrame );
	}
}

} // namespace AI
} // namespace GeneralsX
