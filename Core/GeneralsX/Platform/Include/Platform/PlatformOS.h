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
//  PlatformOS.h
//  Public OS utility facade for GeneralsX (no SDL3 headers exposed)
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Isolate SDL3 OS utilities from GameEngine
//
////////////////////////////////////////////////////////////////////////////////

#pragma once

namespace GeneralsX
{
namespace Platform
{

/**
 * Open a URL in the user's default system browser.
 */
bool openBrowserURL(const char *url);

/**
 * Return true if launching URLs in a system browser is supported on this build.
 */
bool canOpenBrowser();

/**
 * Return the number of logical CPU cores available on the host.
 */
int getLogicalCPUCores();

/**
 * Return the total physical system RAM in megabytes (0 if unavailable).
 */
int getSystemRAMMB();

} // namespace Platform
} // namespace GeneralsX
