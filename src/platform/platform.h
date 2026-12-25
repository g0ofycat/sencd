// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/platform/platform.h: Shared operating-system compatibility helpers
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#ifndef PLATFORM_H
#define PLATFORM_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>
#include <errno.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

typedef SOCKET sencd_socket_t;
#define SENCD_INVALID_SOCKET INVALID_SOCKET
#ifndef PATH_MAX
#define PATH_MAX MAX_PATH
#endif

static inline int socket_runtime_init(void) {
	WSADATA data;
	return WSAStartup(MAKEWORD(2, 2), &data);
}

static inline int socket_close(sencd_socket_t socket) {
	return closesocket(socket);
}

static inline ssize_t socket_send(sencd_socket_t socket, const void *buffer,
								  size_t length, int flags) {
	return send(socket, (const char *)buffer, (int)length, flags);
}

static inline ssize_t socket_recv(sencd_socket_t socket, void *buffer,
								  size_t length, int flags) {
	return recv(socket, (char *)buffer, (int)length, flags);
}

static inline int socket_wait_readable(sencd_socket_t socket,
									   int timeout_ms) {
	fd_set readfds;
	FD_ZERO(&readfds);
	FD_SET(socket, &readfds);

	struct timeval timeout = {
		.tv_sec = timeout_ms / 1000,
		.tv_usec = (timeout_ms % 1000) * 1000
	};
	return select(0, &readfds, NULL, NULL, &timeout);
}

static inline int console_wait_readable(int timeout_ms) {
	DWORD result = WaitForSingleObject(GetStdHandle(STD_INPUT_HANDLE),
									   (DWORD)timeout_ms);
	if (result == WAIT_OBJECT_0)
		return 1;
	return result == WAIT_TIMEOUT ? 0 : -1;
}

static inline int socket_last_error_interrupted(void) {
	return WSAGetLastError() == WSAEINTR;
}

#define inet_pton(family, address, destination) \
	InetPtonA((family), (address), (destination))
#define inet_ntop(family, address, destination, size) \
	InetNtopA((family), (PVOID)(address), (destination), (DWORD)(size))
#else
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

typedef int sencd_socket_t;
#define SENCD_INVALID_SOCKET (-1)

static inline int socket_runtime_init(void) { return 0; }

static inline int socket_close(sencd_socket_t socket) {
	return close(socket);
}

static inline ssize_t socket_send(sencd_socket_t socket, const void *buffer,
								  size_t length, int flags) {
	return send(socket, buffer, length, flags);
}

static inline ssize_t socket_recv(sencd_socket_t socket, void *buffer,
								  size_t length, int flags) {
	return recv(socket, buffer, length, flags);
}

static inline int socket_wait_readable(sencd_socket_t socket,
									   int timeout_ms) {
	fd_set readfds;
	FD_ZERO(&readfds);
	FD_SET(socket, &readfds);

	struct timeval timeout = {
		.tv_sec = timeout_ms / 1000,
		.tv_usec = (timeout_ms % 1000) * 1000
	};
	return select(socket + 1, &readfds, NULL, NULL, &timeout);
}

static inline int console_wait_readable(int timeout_ms) {
	fd_set readfds;
	FD_ZERO(&readfds);
	FD_SET(STDIN_FILENO, &readfds);

	struct timeval timeout = {
		.tv_sec = timeout_ms / 1000,
		.tv_usec = (timeout_ms % 1000) * 1000
	};
	return select(STDIN_FILENO + 1, &readfds, NULL, NULL, &timeout);
}

static inline int socket_last_error_interrupted(void) {
	return errno == EINTR;
}
#endif

static inline uint64_t platform_htonll(uint64_t value) {
	const uint16_t endian_probe = 1;
	if (*(const uint8_t *)&endian_probe == 0)
		return value;

	return ((uint64_t)htonl((uint32_t)value) << 32) |
		   htonl((uint32_t)(value >> 32));
}

static inline uint64_t platform_ntohll(uint64_t value) {
	return platform_htonll(value);
}

#endif
