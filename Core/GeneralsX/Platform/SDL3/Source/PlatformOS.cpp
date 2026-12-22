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
//  PlatformOS.cpp
//  SDL3 / native implementation of OS utility facade (SDL3 linked PRIVATE)
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolate SDL3 OS utilities from GameEngine
//
////////////////////////////////////////////////////////////////////////////////

#include "Platform/PlatformOS.h"

#include <cstdint>
#include <cstdlib>
#include <thread>

#if defined(SAGE_USE_SDL3)
#include <SDL3/SDL.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace GeneralsX
{
namespace Platform
{

bool openBrowserURL(const char *url)
{
	if (!url || url[0] == '\0')
	{
		return false;
	}
#if defined(SAGE_USE_SDL3)
	return SDL_OpenURL(url);
#elif defined(_WIN32)
	HINSTANCE hInst = ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
	return (reinterpret_cast<intptr_t>(hInst) > 32);
#else
	return false;
#endif
}

bool canOpenBrowser()
{
#if defined(SAGE_USE_SDL3) || defined(_WIN32)
	return true;
#else
	return false;
#endif
}

int getLogicalCPUCores()
{
#if defined(SAGE_USE_SDL3)
	return SDL_GetNumLogicalCPUCores();
#else
	return static_cast<int>(std::thread::hardware_concurrency());
#endif
}

int getSystemRAMMB()
{
#if defined(SAGE_USE_SDL3)
	return SDL_GetSystemRAM();
#elif defined(_WIN32)
	MEMORYSTATUSEX memStatus;
	memStatus.dwLength = sizeof(memStatus);
	if (GlobalMemoryStatusEx(&memStatus))
	{
		return static_cast<int>(memStatus.ullTotalPhys / (1024ULL * 1024ULL));
	}
	return 0;
#else
	return 0;
#endif
}

} // namespace Platform
} // namespace GeneralsX
