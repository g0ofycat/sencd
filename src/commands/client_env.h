// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/commands/client_env.h: Console environment for the client
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#ifndef CLIENT_ENV_H
#define CLIENT_ENV_H

#include <stdio.h>
#include <string.h>

#include "utility/clear.h"

#include "../client/client_core.h"
#include "../debug/logs.h"

#include "../sessions/session_manager.h"
#include "../shared/platform.h"
#include "../shared/thread.h"
#include "../tunnel/route.h"
#include "../tunnel/tunnel_compress.h"

//--============
// -- CONSTS
//--============

#define SHELL_PREFIX "sencd-client > "

#define CLIENT_DEFAULT_IP "127.0.0.1"
#define CLIENT_DEFAULT_VNI "10.8.0.2"

//--============
// -- TYPEDEFS
//--============

typedef void (*CLIENT_COMMAND_FUNC)(char **argv);

typedef struct {
	const char *command;
	char **argv;
	CLIENT_COMMAND_FUNC function;
} CLIENT_COMMAND;

typedef struct {
	SESSION_T session;
	CRYPTO_CONTEXT_T identity;
	CONNECTION_T connection;
	TUN_DEVICE_T *tun;
	ROUTE_MANAGER_T route;
	int identity_loaded;
} CLIENT_T;

typedef struct {
	CLIENT_T *client;
	char **argv;
	const char *ip;
	int argc;
	int connection_status;
	uint16_t port;
} CLIENT_THREAD_DATA;

//--============
// -- DEFINITIONS
//--============

/// @brief start client term env and handle all commands
/// @param *argv
void start_client_environment(int argc, char *argv[]);

/// @brief Connect using a reusable client controller (for the GUI)
int client_controller_connect(const char *ip, uint16_t port);

/// @brief Disconnect the reusable client controller
void client_controller_disconnect(void);

/// @brief Restore routes and release all controller resources
void client_controller_cleanup(void);

#endif
