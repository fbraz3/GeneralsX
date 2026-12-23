/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <gtest/gtest.h>
#include <cstring>
#include <string>

#include "GameNetwork/LANDiscoveryPeers.h"

namespace {
const UnsignedInt kPeerA = (10u << 24) | (8u << 16) | (0u << 8) | 2u;       // 10.8.0.2
const UnsignedInt kPeerB = (10u << 24) | (8u << 16) | (0u << 8) | 3u;       // 10.8.0.3
const UnsignedInt kTailnet = (100u << 24) | (101u << 16) | (102u << 8) | 103u; // 100.101.102.103

Bool ParseOne(const char *text, UnsignedInt *outIP)
{
	return LANDiscoveryPeers::parseAddress(text, static_cast<Int>(strlen(text)), outIP);
}
}

TEST(LANDiscoveryPeers, ParsesDottedAddressIntoHostByteOrder)
{
	UnsignedInt ip = 0;
	ASSERT_TRUE(ParseOne("10.8.0.2", &ip));
	EXPECT_EQ(ip, kPeerA);

	ASSERT_TRUE(ParseOne("255.255.255.255", &ip));
	EXPECT_EQ(ip, 0xFFFFFFFFu);

	ASSERT_TRUE(ParseOne("0.0.0.0", &ip));
	EXPECT_EQ(ip, 0u);
}

TEST(LANDiscoveryPeers, RejectsAnythingButFourDecimalOctets)
{
	UnsignedInt ip = 0xDEADBEEFu;
	EXPECT_FALSE(ParseOne("", &ip));
	EXPECT_FALSE(ParseOne("10.8.0", &ip));
	EXPECT_FALSE(ParseOne("10.8.0.", &ip));
	EXPECT_FALSE(ParseOne(".10.8.0.2", &ip));
	EXPECT_FALSE(ParseOne("10..0.2", &ip));
	EXPECT_FALSE(ParseOne("10.8.0.2.1", &ip));
	EXPECT_FALSE(ParseOne("10.8.0.256", &ip));
	EXPECT_FALSE(ParseOne("10.8.0.0002", &ip));
	EXPECT_FALSE(ParseOne("10.8.0.2:8086", &ip));
	EXPECT_FALSE(ParseOne("10.8.0.0/24", &ip));
	EXPECT_FALSE(ParseOne("10.8.0.-2", &ip));
	EXPECT_FALSE(ParseOne("0x0a.8.0.2", &ip));
	EXPECT_FALSE(ParseOne("my-laptop", &ip));
	EXPECT_FALSE(ParseOne("fd7a:115c:a1e0::1", &ip));
	EXPECT_FALSE(LANDiscoveryPeers::parseAddress(nullptr, 8, &ip));
	EXPECT_FALSE(LANDiscoveryPeers::parseAddress("10.8.0.2", 8, nullptr));
	EXPECT_FALSE(LANDiscoveryPeers::parseAddress("10.8.0.2", 0, &ip));

	// A failed parse leaves the output untouched.
	EXPECT_EQ(ip, 0xDEADBEEFu);
}

TEST(LANDiscoveryPeers, ParseAddressHonorsTheGivenLength)
{
	UnsignedInt ip = 0;
	// Only the first eight characters belong to the token.
	ASSERT_TRUE(LANDiscoveryPeers::parseAddress("10.8.0.2,10.8.0.3", 8, &ip));
	EXPECT_EQ(ip, kPeerA);
	EXPECT_FALSE(LANDiscoveryPeers::parseAddress("10.8.0.2,10.8.0.3", 9, &ip));
}

TEST(LANDiscoveryPeers, UnicastFilterRejectsAddressesThatCannotBeAPlayer)
{
	EXPECT_TRUE(LANDiscoveryPeers::isUnicastPeerAddress(kPeerA));
	EXPECT_TRUE(LANDiscoveryPeers::isUnicastPeerAddress(kTailnet));
	EXPECT_TRUE(LANDiscoveryPeers::isUnicastPeerAddress((192u << 24) | (168u << 16) | (1u << 8) | 20u));
	EXPECT_TRUE(LANDiscoveryPeers::isUnicastPeerAddress((223u << 24) | 1u));

	EXPECT_FALSE(LANDiscoveryPeers::isUnicastPeerAddress(0u));                    // 0.0.0.0
	EXPECT_FALSE(LANDiscoveryPeers::isUnicastPeerAddress(1u));                    // 0.0.0.1
	EXPECT_FALSE(LANDiscoveryPeers::isUnicastPeerAddress((127u << 24) | 1u));     // loopback
	EXPECT_FALSE(LANDiscoveryPeers::isUnicastPeerAddress((224u << 24) | 251u));   // multicast
	EXPECT_FALSE(LANDiscoveryPeers::isUnicastPeerAddress((240u << 24) | 1u));     // reserved
	EXPECT_FALSE(LANDiscoveryPeers::isUnicastPeerAddress(0xFFFFFFFFu));           // global broadcast
}

TEST(LANDiscoveryPeers, ParsesListsWithMixedSeparators)
{
	LANDiscoveryPeers peers;
	EXPECT_EQ(peers.getCount(), 0);

	EXPECT_EQ(peers.parse("10.8.0.2, 10.8.0.3;100.101.102.103\t\r\n"), 3);
	EXPECT_EQ(peers.getCount(), 3);
	EXPECT_EQ(peers.getPeer(0), kPeerA);
	EXPECT_EQ(peers.getPeer(1), kPeerB);
	EXPECT_EQ(peers.getPeer(2), kTailnet);
	EXPECT_TRUE(peers.contains(kPeerB));
	EXPECT_FALSE(peers.contains((10u << 24) | (8u << 16) | 4u));

	// Out of range indices return no address.
	EXPECT_EQ(peers.getPeer(-1), 0u);
	EXPECT_EQ(peers.getPeer(3), 0u);
}

TEST(LANDiscoveryPeers, SkipsInvalidEntriesAndDuplicates)
{
	LANDiscoveryPeers peers;
	EXPECT_EQ(peers.parse("10.8.0.2 10.8.0.2 bogus 127.0.0.1 255.255.255.255 0.0.0.0 224.0.0.1 10.8.0.3:8086 10.8.0.3"), 2);
	EXPECT_EQ(peers.getPeer(0), kPeerA);
	EXPECT_EQ(peers.getPeer(1), kPeerB);
}

TEST(LANDiscoveryPeers, EmptyOrNullTextClearsTheList)
{
	LANDiscoveryPeers peers;
	ASSERT_EQ(peers.parse("10.8.0.2"), 1);

	EXPECT_EQ(peers.parse(""), 0);
	EXPECT_EQ(peers.getCount(), 0);
	EXPECT_FALSE(peers.contains(kPeerA));

	ASSERT_EQ(peers.parse("10.8.0.2"), 1);
	EXPECT_EQ(peers.parse(nullptr), 0);
	EXPECT_EQ(peers.getCount(), 0);

	ASSERT_EQ(peers.parse("10.8.0.2"), 1);
	EXPECT_EQ(peers.parse(" ,;  \t"), 0);
	EXPECT_EQ(peers.getCount(), 0);
}

TEST(LANDiscoveryPeers, ParseReplacesThePreviousList)
{
	LANDiscoveryPeers peers;
	ASSERT_EQ(peers.parse("10.8.0.2 10.8.0.3"), 2);
	ASSERT_EQ(peers.parse("100.101.102.103"), 1);
	EXPECT_EQ(peers.getPeer(0), kTailnet);
	EXPECT_FALSE(peers.contains(kPeerA));
	EXPECT_EQ(peers.getPeer(1), 0u);
}

TEST(LANDiscoveryPeers, KeepsOnlyTheFirstMaxPeersEntries)
{
	std::string list;
	for (Int i = 1; i <= LANDiscoveryPeers::MAX_PEERS + 4; ++i)
	{
		list += "10.8.0." + std::to_string(i) + " ";
	}

	LANDiscoveryPeers peers;
	EXPECT_EQ(peers.parse(list.c_str()), static_cast<Int>(LANDiscoveryPeers::MAX_PEERS));
	EXPECT_EQ(peers.getPeer(0), (10u << 24) | (8u << 16) | 1u);
	EXPECT_EQ(peers.getPeer(LANDiscoveryPeers::MAX_PEERS - 1), (10u << 24) | (8u << 16) | static_cast<UnsignedInt>(LANDiscoveryPeers::MAX_PEERS));
	EXPECT_FALSE(peers.contains((10u << 24) | (8u << 16) | static_cast<UnsignedInt>(LANDiscoveryPeers::MAX_PEERS + 1)));
}
