// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/platform/windows/route.c: Windows route management for full-tunnel mode
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#include "../../tunnel/route.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <netioapi.h>

#include <string.h>

static void route_init_entry(MIB_IPFORWARD_ROW2 *row,
		const NET_LUID *interface_luid, NET_IFINDEX interface_index,
		const IN_ADDR *prefix, UCHAR prefix_length,
		const IN_ADDR *next_hop, ULONG metric) {
	InitializeIpForwardEntry(row);
	row->InterfaceLuid = *interface_luid;
	row->InterfaceIndex = interface_index;
	row->DestinationPrefix.Prefix.Ipv4.sin_family = AF_INET;
	row->DestinationPrefix.Prefix.Ipv4.sin_addr = *prefix;
	row->DestinationPrefix.PrefixLength = prefix_length;
	row->NextHop.Ipv4.sin_family = AF_INET;
	row->NextHop.Ipv4.sin_addr = *next_hop;
	row->Metric = metric;
	row->Protocol = MIB_IPPROTO_NETMGMT;
	row->ValidLifetime = ULONG_MAX;
	row->PreferredLifetime = ULONG_MAX;
}

static DWORD route_add_entry(const MIB_IPFORWARD_ROW2 *row, int *created) {
	DWORD result = CreateIpForwardEntry2(row);
	*created = result == NO_ERROR;
	if (result == ERROR_OBJECT_ALREADY_EXISTS)
		return NO_ERROR;
	return result;
}

static DWORD route_delete_entry(const MIB_IPFORWARD_ROW2 *row) {
	DWORD result = DeleteIpForwardEntry2(row);
	if (result == ERROR_NOT_FOUND || result == ERROR_FILE_NOT_FOUND)
		return NO_ERROR;
	return result;
}

static void route_log_error(const char *operation, DWORD error) {
	if (error == ERROR_ACCESS_DENIED) {
		log_msg(ERROR_MSG, CLIENT_RT,
				"%s: access denied; run the client as Administrator",
				operation);
		return;
	}

	log_msg(ERROR_MSG, CLIENT_RT, "%s (Windows error %lu)", operation,
			(unsigned long)error);
}

static int route_get_interface(const char *name, NET_LUID *luid,
		NET_IFINDEX *index) {
	WCHAR alias[64];
	int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1,
			alias, (int)(sizeof(alias) / sizeof(alias[0])));
	if (count == 0)
		return 1;

	DWORD result = ConvertInterfaceAliasToLuid(alias, luid);
	if (result == NO_ERROR)
		result = ConvertInterfaceLuidToIndex(luid, index);
	if (result != NO_ERROR) {
		route_log_error("Could not find the tunnel network interface", result);
		return 1;
	}

	return 0;
}

static int route_parse_ipv4(const char *text, IN_ADDR *address,
		const char *description) {
	if (InetPtonA(AF_INET, text, address) == 1)
		return 0;

	log_msg(ERROR_MSG, CLIENT_RT, "Invalid IPv4 address for %s", description);
	return 1;
}

#define SENCD_DNS_INTERFACE_SETTINGS_VERSION1 1UL
#define SENCD_DNS_SETTING_NAMESERVER 0x0002ULL

typedef struct {
	ULONG Version;
	ULONG64 Flags;
	PWSTR Domain;
	PWSTR NameServer;
	PWSTR SearchList;
	ULONG RegistrationEnabled;
	ULONG RegisterAdapterName;
	ULONG EnableLLMNR;
	ULONG QueryAdapterName;
	PWSTR ProfileNameServer;
} SENCD_DNS_INTERFACE_SETTINGS_T;

typedef DWORD (WINAPI *set_interface_dns_settings_fn)(GUID,
		const SENCD_DNS_INTERFACE_SETTINGS_T *);

static int route_set_dns(const char *ifname, const char *dns_server) {
	HMODULE iphlpapi = GetModuleHandleA("iphlpapi.dll");
	if (iphlpapi == NULL)
		return 1;

	set_interface_dns_settings_fn set_dns =
		(set_interface_dns_settings_fn)GetProcAddress(iphlpapi, "SetInterfaceDnsSettings");
	if (set_dns == NULL)
		return 1;

	NET_LUID luid;
	NET_IFINDEX index;
	if (route_get_interface(ifname, &luid, &index) != 0)
		return 1;

	GUID interface_guid;
	DWORD result = ConvertInterfaceLuidToGuid(&luid, &interface_guid);
	if (result != NO_ERROR) {
		route_log_error("Could not resolve the tunnel interface GUID", result);
		return 1;
	}

	WCHAR dns_wide[128];
	int count = MultiByteToWideChar(CP_UTF8, 0, dns_server, -1,
			dns_wide, (int)(sizeof(dns_wide) / sizeof(dns_wide[0])));
	if (count == 0)
		return 1;

	SENCD_DNS_INTERFACE_SETTINGS_T settings;
	memset(&settings, 0, sizeof(settings));
	settings.Version = SENCD_DNS_INTERFACE_SETTINGS_VERSION1;
	settings.Flags = SENCD_DNS_SETTING_NAMESERVER;
	settings.NameServer = dns_wide;

	result = set_dns(interface_guid, &settings);
	if (result != NO_ERROR) {
		route_log_error("Could not configure DNS on the tunnel interface", result);
		return 1;
	}

	return 0;
}

static void route_build_endpoint_entry(const ROUTE_MANAGER_T *route,
		MIB_IPFORWARD_ROW2 *row) {
	IN_ADDR prefix;
	IN_ADDR next_hop = {0};
	InetPtonA(AF_INET, route->endpoint_ip, &prefix);
	if (route->endpoint_gateway[0] != '\0')
		InetPtonA(AF_INET, route->endpoint_gateway, &next_hop);

	NET_LUID interface_luid;
	memset(&interface_luid, 0, sizeof(interface_luid));
	ConvertInterfaceIndexToLuid(route->endpoint_if_index, &interface_luid);
	route_init_entry(row, &interface_luid, route->endpoint_if_index,
			&prefix, 32, &next_hop, route->endpoint_route_metric);
}

static void route_build_tunnel_entry(const ROUTE_MANAGER_T *route,
		MIB_IPFORWARD_ROW2 *row, uint32_t prefix_value) {
	IN_ADDR prefix;
	IN_ADDR next_hop;
	InetPtonA(AF_INET, prefix_value == 0 ? "0.0.0.0" : "128.0.0.0",
			&prefix);
	InetPtonA(AF_INET, route->tunnel_gateway, &next_hop);

	NET_LUID interface_luid;
	memset(&interface_luid, 0, sizeof(interface_luid));
	ConvertInterfaceIndexToLuid(route->tunnel_if_index, &interface_luid);
	route_init_entry(row, &interface_luid, route->tunnel_if_index,
			&prefix, 1, &next_hop, 1);
}

void route_manager_init(ROUTE_MANAGER_T *route) {
	if (route != NULL)
		memset(route, 0, sizeof(*route));
}

int route_enable(ROUTE_MANAGER_T *route, const char *endpoint_ip,
		const char *tunnel_ifname, const char *tunnel_gateway) {
	if (route == NULL || endpoint_ip == NULL || tunnel_ifname == NULL ||
			tunnel_gateway == NULL ||
			strlen(endpoint_ip) >= sizeof(route->endpoint_ip) ||
			strlen(tunnel_ifname) >= sizeof(route->tunnel_ifname) ||
			strlen(tunnel_gateway) >= sizeof(route->tunnel_gateway)) {
		log_msg(ERROR_MSG, CLIENT_RT, "Invalid route configuration");
		return 1;
	}

	route_manager_init(route);
	strcpy(route->endpoint_ip, endpoint_ip);
	strcpy(route->tunnel_ifname, tunnel_ifname);
	strcpy(route->tunnel_gateway, tunnel_gateway);

	IN_ADDR endpoint_address;
	IN_ADDR tunnel_gateway_address;
	if (route_parse_ipv4(endpoint_ip, &endpoint_address, "server endpoint") != 0 ||
			route_parse_ipv4(tunnel_gateway, &tunnel_gateway_address,
				"tunnel gateway") != 0)
		return 1;

	NET_LUID tunnel_luid;
	NET_IFINDEX tunnel_index;
	if (route_get_interface(tunnel_ifname, &tunnel_luid, &tunnel_index) != 0)
		return 1;
	route->tunnel_if_index = tunnel_index;

	SOCKADDR_INET destination;
	memset(&destination, 0, sizeof(destination));
	destination.Ipv4.sin_family = AF_INET;
	destination.Ipv4.sin_addr = endpoint_address;

	MIB_IPFORWARD_ROW2 best_route;
	SOCKADDR_INET best_source;
	DWORD result = GetBestRoute2(NULL, 0, NULL, &destination, 0,
			&best_route, &best_source);
	if (result != NO_ERROR) {
		route_log_error("Could not determine the route to the server", result);
		return 1;
	}

	if (best_route.InterfaceIndex == tunnel_index) {
		log_msg(ERROR_MSG, CLIENT_RT,
				"Server endpoint already routes through the tunnel");
		return 1;
	}

	route->endpoint_if_index = best_route.InterfaceIndex;
	route->endpoint_route_metric = best_route.Metric;
	if (best_route.NextHop.Ipv4.sin_addr.s_addr != INADDR_ANY &&
			InetNtopA(AF_INET, &best_route.NextHop.Ipv4.sin_addr,
				route->endpoint_gateway, sizeof(route->endpoint_gateway)) == NULL) {
		log_msg(ERROR_MSG, CLIENT_RT, "Could not read the server route gateway");
		return 1;
	}

	if (best_route.DestinationPrefix.PrefixLength < 32) {
		MIB_IPFORWARD_ROW2 endpoint_route;
		route_build_endpoint_entry(route, &endpoint_route);
		result = route_add_entry(&endpoint_route, &route->endpoint_via_gateway);
		if (result != NO_ERROR) {
			route_log_error("Could not preserve the route to the server", result);
			return 1;
		}
	}

	IN_ADDR prefix;
	InetPtonA(AF_INET, "0.0.0.0", &prefix);
	MIB_IPFORWARD_ROW2 tunnel_route;
	int route_created = 0;
	route_init_entry(&tunnel_route, &tunnel_luid, tunnel_index, &prefix, 1,
			&tunnel_gateway_address, 1);
	result = route_add_entry(&tunnel_route, &route_created);
	if (route_created)
		route->tunnel_route_mask |= 1;
	if (result != NO_ERROR) {
		route_log_error("Could not install the first tunnel route", result);
		route_disable(route);
		return 1;
	}

	InetPtonA(AF_INET, "128.0.0.0", &prefix);
	route_init_entry(&tunnel_route, &tunnel_luid, tunnel_index, &prefix, 1,
			&tunnel_gateway_address, 1);
	route_created = 0;
	result = route_add_entry(&tunnel_route, &route_created);
	if (route_created)
		route->tunnel_route_mask |= 2;
	if (result != NO_ERROR) {
		route_log_error("Could not install the second tunnel route", result);
		route_disable(route);
		return 1;
	}

	if (route_set_dns(tunnel_ifname, TUNNEL_DNS_SERVER) == 0)
		route->dns_configured = 1;
	else
		log_msg(WARN_MSG, CLIENT_RT,
				"Could not set tunnel DNS to %s; set DNS on %s manually to browse the web",
				TUNNEL_DNS_SERVER, tunnel_ifname);

	route->enabled = 1;
	log_msg(INFO_MSG, CLIENT_RT,
			"IPv4 default traffic routed through tunnel %s (%s)",
			route->tunnel_ifname, route->tunnel_gateway);
	return 0;
}

void route_disable(ROUTE_MANAGER_T *route) {
	if (route == NULL)
		return;

	route->dns_configured = 0;

	MIB_IPFORWARD_ROW2 row;
	if ((route->tunnel_route_mask & 2) != 0) {
		route_build_tunnel_entry(route, &row, 128);
		DWORD result = route_delete_entry(&row);
		if (result != NO_ERROR)
			route_log_error("Could not remove the second tunnel route", result);
		else
			route->tunnel_route_mask &= (uint8_t)~2;
	}

	if ((route->tunnel_route_mask & 1) != 0) {
		route_build_tunnel_entry(route, &row, 0);
		DWORD result = route_delete_entry(&row);
		if (result != NO_ERROR)
			route_log_error("Could not remove the first tunnel route", result);
		else
			route->tunnel_route_mask &= (uint8_t)~1;
	}

	if (route->endpoint_via_gateway) {
		route_build_endpoint_entry(route, &row);
		DWORD result = route_delete_entry(&row);
		if (result != NO_ERROR)
			route_log_error("Could not remove the server endpoint route", result);
		else
			route->endpoint_via_gateway = 0;
	}

	route->enabled = 0;
}
