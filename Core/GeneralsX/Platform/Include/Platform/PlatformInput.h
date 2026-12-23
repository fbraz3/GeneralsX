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
//  PlatformInput.h
//  Public factory entry points for platform GameEngine, Keyboard, and Mouse
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolate SDL3 input in Core/GeneralsX/Platform
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

class GameEngine;
class Keyboard;
class Mouse;

namespace GeneralsX
{
namespace Platform
{

/**
 * Instantiate the platform GameEngine implementation (SDL3GameEngine).
 */
GameEngine *createGameEngine();

/**
 * Instantiate the platform Keyboard implementation (SDL3Keyboard).
 */
Keyboard *createKeyboard();

/**
 * Instantiate the platform Mouse implementation (SDL3Mouse).
 * Aborts if the active GameEngine does not hold an initialized SDL window.
 */
Mouse *createMouse();

} // namespace Platform
} // namespace GeneralsX
