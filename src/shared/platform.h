// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/shared/platform.h: Platform compatibility helpers
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdint.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <BaseTsd.h>

#ifndef _SSIZE_T_DEFINED
#ifdef _WIN64
typedef SSIZE_T ssize_t;
#else
typedef int ssize_t;
#endif
#define _SSIZE_T_DEFINED
#endif
typedef SOCKET socket_t;
#define SENCD_INVALID_SOCKET INVALID_SOCKET
#define SENCD_SOCKET_ERROR SOCKET_ERROR

static inline int platform_socket_close(socket_t socket) {
	return closesocket(socket);
}

static inline int platform_socket_valid(socket_t socket) {
	return socket != INVALID_SOCKET;
}

static inline int platform_socket_init(void) {
	WSADATA data;
	return WSAStartup(MAKEWORD(2, 2), &data);
}

static inline void platform_socket_cleanup(void) {
	WSACleanup();
}

/// @brief check whether a TCP socket is still connected without consuming data
/// @param socket
/// @return int: 1 when alive or unknown, 0 when the peer has closed / errored
static inline int platform_socket_alive(socket_t socket) {
	if (!platform_socket_valid(socket))
		return 0;

	fd_set readfds;
	FD_ZERO(&readfds);
	FD_SET(socket, &readfds);
	struct timeval timeout = {.tv_sec = 0, .tv_usec = 0};
	int ready = select(0, &readfds, NULL, NULL, &timeout);
	if (ready == 0)
		return 1;
	if (ready < 0)
		return WSAGetLastError() == WSAEINTR;

	char probe;
	int received = recv(socket, &probe, 1, MSG_PEEK);
	if (received > 0)
		return 1;
	if (received < 0 && WSAGetLastError() == WSAEWOULDBLOCK)
		return 1;
	return 0;
}
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

typedef int socket_t;
#define SENCD_INVALID_SOCKET (-1)
#define SENCD_SOCKET_ERROR (-1)

static inline int platform_socket_close(socket_t socket) {
	return close(socket);
}

static inline int platform_socket_valid(socket_t socket) {
	return socket >= 0;
}

static inline int platform_socket_init(void) {
	return 0;
}

static inline void platform_socket_cleanup(void) {
}

/// @brief check whether a TCP socket is still connected without consuming data
/// @param socket
/// @return int: 1 when alive or unknown, 0 when the peer has closed / errored
static inline int platform_socket_alive(socket_t socket) {
	if (!platform_socket_valid(socket))
		return 0;

	char probe;
	ssize_t received = recv(socket, &probe, 1, MSG_PEEK | MSG_DONTWAIT);
	if (received > 0)
		return 1;
	if (received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
		return 1;
	return 0;
}
#endif

static inline int platform_socket_set_nonblocking(socket_t socket) {
#ifdef _WIN32
	u_long mode = 1;
	return ioctlsocket(socket, FIONBIO, &mode);
#else
	int flags = fcntl(socket, F_GETFL, 0);
	if (flags < 0)
		return -1;
	return fcntl(socket, F_SETFL, flags | O_NONBLOCK);
#endif
}

#ifdef _WIN32
#define SENCD_SELECT_NFDS(socket) 0
#else
#define SENCD_SELECT_NFDS(socket) ((socket) + 1)
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static inline uint32_t platform_htobe32(uint32_t value) {
	return htonl(value);
}

static inline uint32_t platform_be32toh(uint32_t value) {
	return ntohl(value);
}

static inline uint64_t platform_htobe64(uint64_t value) {
	const uint16_t endian_probe = 1;
	if (*(const uint8_t *)&endian_probe == 0)
		return value;

	return ((uint64_t)htonl((uint32_t)value) << 32) |
		   htonl((uint32_t)(value >> 32));
}

static inline uint64_t platform_be64toh(uint64_t value) {
	return platform_htobe64(value);
}

#endif
