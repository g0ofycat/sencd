// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/platform/windows/route.c: Windows route management for full-tunnel mode
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#include "../../tunnel/route.h"

#include <string.h>

void route_manager_init(ROUTE_MANAGER_T *route) {
	if (route != NULL)
		memset(route, 0, sizeof(*route));
}

int route_enable(ROUTE_MANAGER_T *route, const char *endpoint_ip,
		const char *tunnel_ifname, const char *tunnel_gateway) {
	(void)endpoint_ip;
	(void)tunnel_ifname;
	(void)tunnel_gateway;

	if (route != NULL)
		route_manager_init(route);

	log_msg(WARN_MSG, CLIENT_RT, "Automatic route setup is not implemented on Windows yet");
	return 1;
}

void route_disable(ROUTE_MANAGER_T *route) {
	if (route == NULL)
		return;

	route->enabled = 0;
	route->endpoint_via_gateway = 0;
}
