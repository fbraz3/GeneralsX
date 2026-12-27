/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <cstdint>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/uio.h>

// GeneralsX @bugfix Captain97r 27/12/2026 Select a source address per datagram without binding the discovery socket.
inline int sendFromIPv4(int fd, const unsigned char *data, size_t length, sockaddr_in &to, std::uint32_t sourceIP)
{
	// Let the kernel select the route, but keep the sender address known to the other players.
	in_pktinfo info{};
	info.ipi_spec_dst.s_addr = htonl(sourceIP);
	alignas(cmsghdr) unsigned char control[CMSG_SPACE(sizeof(info))]{};
	iovec payload{const_cast<unsigned char *>(data), length};
	msghdr message{};
	message.msg_name = &to;
	message.msg_namelen = sizeof(to);
	message.msg_iov = &payload;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof(control);

	cmsghdr *header = CMSG_FIRSTHDR(&message);
	header->cmsg_level = IPPROTO_IP;
	header->cmsg_type = IP_PKTINFO;
	header->cmsg_len = CMSG_LEN(sizeof(info));
	std::memcpy(CMSG_DATA(header), &info, sizeof(info));
	return static_cast<int>(sendmsg(fd, &message, 0));
}
