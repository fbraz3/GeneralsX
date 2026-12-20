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

// LANDiscoveryPeers.h /////////////////////////////////////////////////////////
// User-configured unicast destinations for LAN lobby discovery
////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "Lib/BaseType.h"

// GeneralsX @feature sam27697 20/12/2026 List of peer addresses that receive LAN lobby traffic by unicast.
// Layer 3 tunnels (WireGuard, Tailscale) route unicast packets only, so subnet and global broadcasts
// never reach the other players. Sending the same lobby packets to each listed peer makes hosted games
// and lobby players discoverable over such tunnels. See issue #432.
class LANDiscoveryPeers
{
public:
	enum
	{
		MAX_PEERS = 16
	};

	LANDiscoveryPeers();

	void clear();

	/**
	 * Replace the list with the addresses found in text: dotted IPv4 addresses separated by spaces,
	 * tabs, commas or semicolons. Entries that are not a plain dotted IPv4 unicast address, duplicates
	 * and entries beyond MAX_PEERS are skipped. Returns the count of peers stored.
	 */
	Int parse(const char *text);

	Int getCount() const { return m_count; }

	/// Peer address in host byte order, or 0 when index is out of range.
	UnsignedInt getPeer(Int index) const;

	Bool contains(UnsignedInt ip) const;

	/**
	 * Parse one dotted IPv4 address ("10.8.0.2") of the given length into host byte order.
	 * Accepts only four decimal octets in the range 0-255. Returns FALSE for anything else,
	 * including host names, ports and CIDR suffixes.
	 */
	static Bool parseAddress(const char *text, Int length, UnsignedInt *outIP);

	/**
	 * TRUE when ip (host byte order) can be the unicast address of another player:
	 * not 0.0.0.0/8, not 127.0.0.0/8 loopback, not multicast, reserved or 255.255.255.255.
	 */
	static Bool isUnicastPeerAddress(UnsignedInt ip);

private:
	UnsignedInt m_peers[MAX_PEERS];
	Int m_count;
};
