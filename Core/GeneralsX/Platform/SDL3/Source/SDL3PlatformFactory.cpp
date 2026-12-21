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
//  SDL3PlatformFactory.cpp
//  Factory implementations for PlatformInput (GameEngine, Keyboard, Mouse)
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolate SDL3 input creation in Core/GeneralsX/Platform
//
////////////////////////////////////////////////////////////////////////////////

#if defined(SAGE_USE_SDL3) || !defined(_WIN32)

#include "Platform/PlatformInput.h"
#include "SDL3Platform/SDL3GameEngine.h"
#include "SDL3Platform/SDL3Keyboard.h"
#include "SDL3Platform/SDL3Mouse.h"

#include <cstdio>
#include <cstdlib>

namespace GeneralsX
{
namespace Platform
{

GameEngine *createGameEngine()
{
	return NEW SDL3GameEngine();
}

Keyboard *createKeyboard()
{
	return NEW SDL3Keyboard();
}

Mouse *createMouse()
{
	// GeneralsX @bugfix BenderAI 14/03/2026 SDL3 mouse creation must fail fast instead of returning nullptr.
	// SDL3 mouse requires the pre-initialized SDL3GameEngine window.
	SDL3GameEngine *sdlEngine = dynamic_cast<SDL3GameEngine *>(TheGameEngine);
	if (sdlEngine && sdlEngine->getSDLWindow())
	{
		return NEW SDL3Mouse(sdlEngine->getSDLWindow());
	}
	fprintf(stderr, "FATAL: Platform::createMouse() requires SDL3GameEngine with an initialized SDL window\n");
	std::abort();
}

} // namespace Platform
} // namespace GeneralsX

#endif // defined(SAGE_USE_SDL3) || !defined(_WIN32)
