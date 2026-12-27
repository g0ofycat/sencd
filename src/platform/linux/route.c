// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/platform/linux/route.c: Linux route management for full-tunnel mode
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#include "../../tunnel/route.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int run_cmd(const char *cmd) {
	int rc = system(cmd);
	return rc == 0 ? 0 : 1;
}

static int read_line_cmd(const char *cmd, char *out, size_t out_size) {
	FILE *pipe = popen(cmd, "r");
	if (pipe == NULL)
		return 1;

	if (fgets(out, (int)out_size, pipe) == NULL) {
		pclose(pipe);
		out[0] = '\0';
		return 1;
	}

	pclose(pipe);
	out[strcspn(out, "\n")] = '\0';
	return 0;
}

static int parse_default_route(const char *line, char *gateway, size_t gateway_size,
		char *dev, size_t dev_size) {
	gateway[0] = '\0';
	dev[0] = '\0';

	const char *p = strstr(line, "via ");
	if (p != NULL) {
		p += 4;
		size_t i = 0;
		while (p[i] && p[i] != ' ' && i + 1 < gateway_size) {
			gateway[i] = p[i];
			i++;
		}
		gateway[i] = '\0';
	}

	p = strstr(line, "dev ");
	if (p != NULL) {
		p += 4;
		size_t i = 0;
		while (p[i] && p[i] != ' ' && i + 1 < dev_size) {
			dev[i] = p[i];
			i++;
		}
		dev[i] = '\0';
	}

	return dev[0] == '\0' ? 1 : 0;
}

static int parse_route_get(const char *line, char *gateway, size_t gateway_size,
		char *dev, size_t dev_size) {
	return parse_default_route(line, gateway, gateway_size, dev, dev_size);
}

static int route_set_dns(const ROUTE_MANAGER_T *route, int enable) {
	char cmd[512];
	if (run_cmd("command -v resolvectl >/dev/null 2>&1") != 0)
		return 1;

	if (enable)
		snprintf(cmd, sizeof(cmd), "resolvectl dns %s %s",
				route->tunnel_ifname, TUNNEL_DNS_SERVER);
	else
		snprintf(cmd, sizeof(cmd), "resolvectl revert %s", route->tunnel_ifname);

	return run_cmd(cmd);
}

void route_manager_init(ROUTE_MANAGER_T *route) {
	memset(route, 0, sizeof(*route));
}

int route_enable(ROUTE_MANAGER_T *route, const char *endpoint_ip,
		const char *tunnel_ifname, const char *tunnel_gateway) {
	if (route == NULL || endpoint_ip == NULL || tunnel_ifname == NULL || tunnel_gateway == NULL)
		return 1;

	route_manager_init(route);
	strncpy(route->endpoint_ip, endpoint_ip, sizeof(route->endpoint_ip) - 1);
	strncpy(route->tunnel_ifname, tunnel_ifname, sizeof(route->tunnel_ifname) - 1);
	strncpy(route->tunnel_gateway, tunnel_gateway, sizeof(route->tunnel_gateway) - 1);

	char line[512];
	if (read_line_cmd("ip route show default | head -n 1", line, sizeof(line)) == 0)
		parse_default_route(line, route->original_gateway, sizeof(route->original_gateway),
				route->original_dev, sizeof(route->original_dev));

	char cmd[512];
	snprintf(cmd, sizeof(cmd), "ip route get %s | head -n 1", endpoint_ip);
	if (read_line_cmd(cmd, line, sizeof(line)) == 0)
		parse_route_get(line, route->endpoint_gateway, sizeof(route->endpoint_gateway),
				route->endpoint_dev, sizeof(route->endpoint_dev));

	if (route->endpoint_dev[0] != '\0' && strcmp(route->endpoint_dev, route->tunnel_ifname) != 0) {
		if (route->endpoint_gateway[0] != '\0')
			snprintf(cmd, sizeof(cmd), "ip route replace %s/32 via %s dev %s",
					route->endpoint_ip, route->endpoint_gateway, route->endpoint_dev);
		else
			snprintf(cmd, sizeof(cmd), "ip route replace %s/32 dev %s",
					route->endpoint_ip, route->endpoint_dev);

		if (run_cmd(cmd) == 0)
			route->endpoint_via_gateway = 1;
	}

	if (route->original_gateway[0] != '\0' && route->original_dev[0] != '\0')
		snprintf(cmd, sizeof(cmd), "ip route del default via %s dev %s",
				route->original_gateway, route->original_dev);
	else
		snprintf(cmd, sizeof(cmd), "ip route del default");

	run_cmd(cmd);

	snprintf(cmd, sizeof(cmd), "ip route add default via %s dev %s metric 1",
			route->tunnel_gateway, route->tunnel_ifname);
	if (run_cmd(cmd) != 0) {
		snprintf(cmd, sizeof(cmd), "ip route replace default via %s dev %s metric 1",
				route->tunnel_gateway, route->tunnel_ifname);
		if (run_cmd(cmd) != 0) {
			log_msg(ERROR_MSG, CLIENT_RT, "Failed to install tunnel default route");
			route_disable(route);
			return 1;
		}
	}

	route->enabled = 1;
	if (route_set_dns(route, 1) == 0)
		route->dns_configured = 1;
	else
		log_msg(WARN_MSG, CLIENT_RT,
				"Could not set tunnel DNS to %s; set DNS on %s manually to browse the web",
				TUNNEL_DNS_SERVER, route->tunnel_ifname);

	log_msg(INFO_MSG, CLIENT_RT, "Default route set via tunnel %s (%s)",
			route->tunnel_ifname, route->tunnel_gateway);
	return 0;
}

void route_disable(ROUTE_MANAGER_T *route) {
	char cmd[512];

	if (route == NULL)
		return;

	if (route->dns_configured && route->tunnel_ifname[0] != '\0') {
		route_set_dns(route, 0);
		route->dns_configured = 0;
	}

	if (route->enabled && route->tunnel_gateway[0] != '\0' && route->tunnel_ifname[0] != '\0') {
		snprintf(cmd, sizeof(cmd), "ip route del default via %s dev %s metric 1",
				route->tunnel_gateway, route->tunnel_ifname);
		run_cmd(cmd);
	}

	if (route->enabled && route->original_dev[0] != '\0') {
		if (route->original_gateway[0] != '\0')
			snprintf(cmd, sizeof(cmd), "ip route add default via %s dev %s",
					route->original_gateway, route->original_dev);
		else
			snprintf(cmd, sizeof(cmd), "ip route add default dev %s", route->original_dev);
		run_cmd(cmd);
	}

	if (route->endpoint_via_gateway && route->endpoint_ip[0] != '\0') {
		snprintf(cmd, sizeof(cmd), "ip route del %s/32", route->endpoint_ip);
		run_cmd(cmd);
	}

	route->enabled = 0;
	route->endpoint_via_gateway = 0;
}
