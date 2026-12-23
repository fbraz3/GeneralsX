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
//  SDL3OSDisplay.cpp
//  POSIX OSDisplay fallback implementations (busy cursor and warning dialog)
//  GeneralsX @refactor Mr. Meeseeks 21/12/2026 Consolidate duplicated LinuxStubs.cpp
//
////////////////////////////////////////////////////////////////////////////////

#ifndef _WIN32

#include <cstdio>
#include "Lib/BaseType.h"
#include "Common/AsciiString.h"

/**
 * OSDisplaySetBusyState - Set cursor busy/not busy
 */
void OSDisplaySetBusyState(bool is_busy, bool force_update)
{
	fprintf(stderr, "INFO: OSDisplaySetBusyState(%s, %s) - Linux stub\n",
		is_busy ? "true" : "false", force_update ? "true" : "false");
}

/**
 * OSDisplayWarningBox - Show warning dialog
 */
void OSDisplayWarningBox(AsciiString title, AsciiString message, unsigned int icon_type, unsigned int button_type)
{
	(void)icon_type;
	(void)button_type;
	fprintf(stderr, "WARNING: OSDisplayWarningBox('%s', '%s') - Linux stub\n",
		title.str() ? title.str() : "(null)",
		message.str() ? message.str() : "(null)");
}

#endif // !_WIN32
