// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/sessions/session_manager.h: Manage all sessions along with their data
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#ifndef SESSION_MANAGER_H
#define SESSION_MANAGER_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "session.h"

#include "../shared/platform.h"
#include "../shared/thread.h"
#include "../tunnel/tun.h"
#include "../tunnel/tunnel_compress.h"
#include "../tunnel/tunnel_packet.h"

//--============
// -- CONSTS
//--============

#define MAX_SESSIONS 1024

#define SERVER_DEFAULT_VNI "10.8.0.1"
#define DEFAULT_NETMASK "255.255.255.0"

//--============
// -- TYPEDEFS
//--============

typedef struct {
	SESSION_T *sessions[MAX_SESSIONS];
	CRYPTO_CONTEXT_T identity;
	thread_mutex_t lock;
	TUN_DEVICE_T *tun;
	uint32_t session_count;
	socket_t udp_socket;
} SESSION_MANAGER_T;

//--============
// -- DEFINITIONS
//--============

/// @brief initialize the session manager
/// @param *manager
/// @return int: success bool
int session_manager_init(SESSION_MANAGER_T *manager);

/// @brief create, handshake, and add a session
/// @param *manager
/// @param role
/// @param socket
/// @param *ip
/// @return SESSION_T*: NULL on failure
SESSION_T *session_manager_connect(SESSION_MANAGER_T *manager,
								   SESSION_ROLE_T role, socket_t socket,
								   const char *ip);

/// @brief disconnect all sessions
/// @param *manager
void session_manager_disconnect_all(SESSION_MANAGER_T *manager);

/// @brief add a session to the manager
/// @param *manager
/// @param *session
/// @return int: success bool
int session_manager_add(SESSION_MANAGER_T *manager, SESSION_T *session);

/// @brief remove a session from the manager
/// @param *manager
/// @param session_id
/// @return int: success bool
int session_manager_remove(SESSION_MANAGER_T *manager, uint64_t session_id);

/// @brief find a session by its id
/// @param *manager
/// @param session_id
/// @return SESSION_T*: session or NULL
SESSION_T *session_manager_get(SESSION_MANAGER_T *manager, uint64_t session_id);

/// @brief bind UDP endpoint to managers port
/// @param *manager
/// @param port
/// @return int: success bool
int session_manager_udp_bind(SESSION_MANAGER_T *manager, uint16_t port);

/// @brief recv packets from UDP socket
/// @param *arg
void *session_manager_udp_listener(void *arg);

/// @brief send packet through the udp tunnel
/// @param *arg
void *session_manager_tun_sender(void *arg);

#endif
