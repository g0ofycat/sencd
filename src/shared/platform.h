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

typedef SSIZE_T ssize_t;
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
#else
#include <arpa/inet.h>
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
#endif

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
