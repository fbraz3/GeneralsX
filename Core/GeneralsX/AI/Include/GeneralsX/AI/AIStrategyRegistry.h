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

// GeneralsX @refactor fbraz3 17/12/2026 Descriptor-driven registry for modular AI strategies

#pragma once

#ifndef _GENERALSX_AI_STRATEGY_REGISTRY_H_
#define _GENERALSX_AI_STRATEGY_REGISTRY_H_

#include "GeneralsX/AI/IAIStrategy.h"

class GameWindow;
typedef Int Color;

namespace GeneralsX
{
namespace AI
{

enum class AIGameMode : Int
{
	Skirmish = 0,
	LAN = 1,
	Online = 2,
	Challenge = 3
};

constexpr Int kNoAISlotState = -1;

struct AIStrategyDescriptor
{
	AIStrategyType type;
	const char *id;
	const wchar_t *displayName;
	const wchar_t *challengeLabel;
	Int slotState;
	char wireCode;
	Bool skirmishEnabled;
	Bool lanEnabled;
	Bool onlineEnabled;
	Bool challengeEnabled;
	Bool challengeMapReveal;
	IAIStrategy *(*create)();
};

const AIStrategyDescriptor *const *getRegisteredAIStrategies( Int &outCount );
const AIStrategyDescriptor *findAIStrategyByType( AIStrategyType type );
const AIStrategyDescriptor *findAIStrategyById( const char *id );
const AIStrategyDescriptor *findAIStrategyBySlotState( Int slotState );
const AIStrategyDescriptor *findAIStrategyByWireCode( char wireCode );

Bool isAIStrategyEnabledForMode( const AIStrategyDescriptor &desc, AIGameMode mode );
Bool isCustomAISlotState( Int slotState );
void populateAIStrategyComboBox( GameWindow *comboBox, Color textColor, AIGameMode mode );

} // namespace AI
} // namespace GeneralsX

#endif // _GENERALSX_AI_STRATEGY_REGISTRY_H_
