// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/tunnel/route.h: Client route management for full-tunnel mode
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#ifndef ROUTE_H
#define ROUTE_H

#include <stdint.h>

#include "../debug/logs.h"

#define TUNNEL_DNS_SERVER "1.1.1.1"

//--============
// -- TYPEDEFS
//--============

typedef struct {
	char endpoint_ip[64];
	char endpoint_dev[64];
	char endpoint_gateway[64];
	char original_gateway[64];
	char original_dev[64];
	char tunnel_ifname[64];
	char tunnel_gateway[64];
	uint32_t endpoint_if_index;
	uint32_t tunnel_if_index;
	uint32_t endpoint_route_metric;
	uint8_t tunnel_route_mask;
	int enabled;
	int endpoint_via_gateway;
	int dns_configured;
} ROUTE_MANAGER_T;

//--============
// -- DEFINITIONS
//--============

/// @brief initialize route manager state
/// @param *route
void route_manager_init(ROUTE_MANAGER_T *route);

/// @brief route default traffic through the tunnel interface
/// @param *route
/// @param *endpoint_ip: server endpoint that must stay reachable outside tunnel
/// @param *tunnel_ifname
/// @param *tunnel_gateway
/// @return int: success bool
int route_enable(ROUTE_MANAGER_T *route, const char *endpoint_ip,
				 const char *tunnel_ifname, const char *tunnel_gateway);

/// @brief restore routes changed by route_enable
/// @param *route
void route_disable(ROUTE_MANAGER_T *route);

#endif
