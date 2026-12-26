// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/tunnel/tun.h: TUN device interface, each OS handles tunneling
 * differently so implementations are in 'src/platform/'
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#ifndef TUN_H
#define TUN_H

#ifdef _WIN32
#include <BaseTsd.h>
#ifndef _SSIZE_T_DEFINED
#ifdef _WIN64
typedef SSIZE_T ssize_t;
#else
typedef int ssize_t;
#endif
#define _SSIZE_T_DEFINED
#endif
#else
#include <sys/types.h>
#endif

#include <stddef.h>
#include <stdint.h>

#include "../debug/logs.h"

//--============
// -- CONSTS
//--============

#define SERVER_TUN_INTERFACE_NAME "sencd0"
#define CLIENT_TUN_INTERFACE_NAME "sencd1"

// Conservative MTU: 1500 (path) - 20 (IPv4) - 8 (UDP) - 16 (tunnel header)
// - 16 (AEAD tag) - 5 (compression header) - 55 (safety margin) = 1380.
#define TUN_INTERFACE_MTU 1380

//--============
// -- TYPEDEFS
//--============

typedef struct TUN_DEVICE TUN_DEVICE_T;

typedef struct {
	const char *address;
	const char *netmask;
	const char *ifname;
} TUN_CONFIG_T;

//--============
// -- DEFINITIONS
//--============

/// @brief open and configure a TUN interface
/// @param *config: address/netmask to assign to the interface
/// @return TUN_DEVICE_T*: NULL on failure
TUN_DEVICE_T *tun_open(const TUN_CONFIG_T *config);

/// @brief read one raw IP packet from the TUN device
/// @param *dev
/// @param *buffer, buffer_size: output buffer
/// @return ssize_t: bytes read, 0 when no packet is available, -1 on error
ssize_t tun_read(TUN_DEVICE_T *dev, uint8_t *buffer, size_t buffer_size);

/// @brief write one raw IP packet to the TUN device
/// @param *dev
/// @param *buffer, length: packet to write
/// @return ssize_t: bytes written, -1 on error
ssize_t tun_write(TUN_DEVICE_T *dev, const uint8_t *buffer, size_t length);

/// @brief wait until the TUN device has a packet to read
/// @param *dev
/// @param timeout_ms: maximum time to wait in milliseconds
/// @return int: 1 when readable, 0 on timeout, -1 on error
int tun_wait_readable(TUN_DEVICE_T *dev, int timeout_ms);

/// @brief close and clean up the TUN device
/// @param *dev
void tun_close(TUN_DEVICE_T *dev);

#endif
