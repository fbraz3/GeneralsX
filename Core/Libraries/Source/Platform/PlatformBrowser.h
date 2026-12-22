/*
**	Command & Conquer(tm)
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

// PlatformBrowser.h - Cross-platform default web browser dispatch
// GeneralsX @feature fbraz3 27/09/2026 Platform abstraction for browser launching
// GeneralsX @refactor Mr. Meeseeks 21/12/2026 Delegate to Platform/PlatformOS.h (no SDL3 header leak)

#pragma once

#include "Platform/PlatformOS.h"

namespace Platform {

inline bool OpenBrowserURL(const char *url)
{
	return GeneralsX::Platform::openBrowserURL(url);
}

inline bool CanOpenBrowser()
{
	return GeneralsX::Platform::canOpenBrowser();
}

} // namespace Platform
