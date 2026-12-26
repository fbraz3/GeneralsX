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

// LANDiscoveryPeers.cpp ///////////////////////////////////////////////////////
// User-configured unicast destinations for LAN lobby discovery
////////////////////////////////////////////////////////////////////////////////

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "GameNetwork/LANDiscoveryPeers.h"

// GeneralsX @feature sam27697 20/12/2026 Parse and hold the LAN discovery peer list (issue #432).

static Bool IsPeerListSeparator(char c)
{
	return c == ' ' || c == '\t' || c == ',' || c == ';' || c == '\r' || c == '\n';
}

LANDiscoveryPeers::LANDiscoveryPeers()
{
	clear();
}

void LANDiscoveryPeers::clear()
{
	m_count = 0;
	for (Int i = 0; i < MAX_PEERS; ++i)
	{
		m_peers[i] = 0;
	}
}

Bool LANDiscoveryPeers::parseAddress(const char *text, Int length, UnsignedInt *outIP)
{
	if (text == nullptr || outIP == nullptr || length <= 0)
	{
		return FALSE;
	}

	UnsignedInt ip = 0;
	Int octets = 0;
	Int pos = 0;
	while (octets < 4)
	{
		// One to three decimal digits per octet.
		UnsignedInt value = 0;
		Int digits = 0;
		while (pos < length && text[pos] >= '0' && text[pos] <= '9' && digits < 3)
		{
			value = value * 10 + static_cast<UnsignedInt>(text[pos] - '0');
			++pos;
			++digits;
		}

		if (digits == 0 || value > 255)
		{
			return FALSE;
		}

		ip = (ip << 8) | value;
		++octets;

		if (octets < 4)
		{
			if (pos >= length || text[pos] != '.')
			{
				return FALSE;
			}
			++pos;
		}
	}

	// Anything left over (a fourth digit, a port, a CIDR suffix) makes the entry invalid.
	if (pos != length)
	{
		return FALSE;
	}

	*outIP = ip;
	return TRUE;
}

Bool LANDiscoveryPeers::isUnicastPeerAddress(UnsignedInt ip)
{
	const UnsignedInt firstOctet = ip >> 24;
	if (firstOctet == 0 || firstOctet == 127 || firstOctet >= 224)
	{
		return FALSE;
	}

	return TRUE;
}

Int LANDiscoveryPeers::parse(const char *text)
{
	clear();

	if (text == nullptr)
	{
		return 0;
	}

	const char *cursor = text;
	while (*cursor != '\0')
	{
		while (*cursor != '\0' && IsPeerListSeparator(*cursor))
		{
			++cursor;
		}

		const char *tokenStart = cursor;
		while (*cursor != '\0' && !IsPeerListSeparator(*cursor))
		{
			++cursor;
		}

		const Int tokenLength = static_cast<Int>(cursor - tokenStart);
		if (tokenLength == 0)
		{
			continue;
		}

		UnsignedInt ip = 0;
		if (!parseAddress(tokenStart, tokenLength, &ip) || !isUnicastPeerAddress(ip))
		{
			DEBUG_LOG(("LANDiscoveryPeers::parse - skipping invalid peer entry '%.*s'", tokenLength, tokenStart));
			continue;
		}

		if (contains(ip))
		{
			continue;
		}

		if (m_count >= MAX_PEERS)
		{
			DEBUG_LOG(("LANDiscoveryPeers::parse - peer list is full, ignoring entries after the first %d", MAX_PEERS));
			break;
		}

		m_peers[m_count++] = ip;
	}

	return m_count;
}

UnsignedInt LANDiscoveryPeers::getPeer(Int index) const
{
	if (index < 0 || index >= m_count)
	{
		return 0;
	}

	return m_peers[index];
}

Bool LANDiscoveryPeers::contains(UnsignedInt ip) const
{
	for (Int i = 0; i < m_count; ++i)
	{
		if (m_peers[i] == ip)
		{
			return TRUE;
		}
	}

	return FALSE;
}
