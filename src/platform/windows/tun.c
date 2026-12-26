// SPDX-License-Identifier: GPL-3.0-only
/*
 *	src/platform/windows/tun.c: Windows TUN device implementation
 *
 *	Copyright (C) 2026 Clinton Ung-davy
 */

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef _Return_type_success_
#define _Return_type_success_(x)
#endif
#ifndef _Must_inspect_result_
#define _Must_inspect_result_
#endif
#ifndef _Post_maybenull_
#define _Post_maybenull_
#endif
#ifndef _Post_writable_byte_size_
#define _Post_writable_byte_size_(x)
#endif
#ifndef _In_
#define _In_
#endif
#ifndef _In_z_
#define _In_z_
#endif
#ifndef _In_opt_
#define _In_opt_
#endif
#ifndef _Out_
#define _Out_
#endif

#include "wintun.h"
#include "../../tunnel/tun.h"

//--============
// -- LOGIC
//--============

static HMODULE wintun_module;

static WINTUN_CREATE_ADAPTER_FUNC *WintunCreateAdapter;
static WINTUN_CLOSE_ADAPTER_FUNC *WintunCloseAdapter;
static WINTUN_START_SESSION_FUNC *WintunStartSession;
static WINTUN_END_SESSION_FUNC *WintunEndSession;
static WINTUN_GET_READ_WAIT_EVENT_FUNC *WintunGetReadWaitEvent;
static WINTUN_RECEIVE_PACKET_FUNC *WintunReceivePacket;
static WINTUN_RELEASE_RECEIVE_PACKET_FUNC *WintunReleaseReceivePacket;
static WINTUN_ALLOCATE_SEND_PACKET_FUNC *WintunAllocateSendPacket;
static WINTUN_SEND_PACKET_FUNC *WintunSendPacket;
static WINTUN_GET_ADAPTER_LUID_FUNC *WintunGetAdapterLUID;

struct TUN_DEVICE {
	WINTUN_ADAPTER_HANDLE adapter;
	WINTUN_SESSION_HANDLE session;
	char name[128];
};

static int tun_load_wintun(void) {
	if (wintun_module)
		return 0;

	wintun_module = LoadLibraryExW(L"wintun.dll", NULL,
			LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (wintun_module == NULL)
		return 1;

#define LOAD_WINTUN(name)                                                    \
	do {                                                                     \
		*(FARPROC *)(void *)&name = GetProcAddress(wintun_module, #name);    \
		if ((name) == NULL) {                                                \
			FreeLibrary(wintun_module);                                      \
			wintun_module = NULL;                                            \
			return 1;                                                        \
		}                                                                    \
	} while (0)

	LOAD_WINTUN(WintunCreateAdapter);
	LOAD_WINTUN(WintunCloseAdapter);
	LOAD_WINTUN(WintunStartSession);
	LOAD_WINTUN(WintunEndSession);
	LOAD_WINTUN(WintunGetReadWaitEvent);
	LOAD_WINTUN(WintunReceivePacket);
	LOAD_WINTUN(WintunReleaseReceivePacket);
	LOAD_WINTUN(WintunAllocateSendPacket);
	LOAD_WINTUN(WintunSendPacket);
	LOAD_WINTUN(WintunGetAdapterLUID);

#undef LOAD_WINTUN

	return 0;
}

static void tun_name_to_wide(const char *name, WCHAR *wide, size_t wide_count) {
	size_t i = 0;
	for (; i + 1 < wide_count && name[i] != '\0'; i++)
		wide[i] = (WCHAR)(unsigned char)name[i];
	wide[i] = L'\0';
}

static int tun_mask_to_prefix(uint32_t mask_network_order, UCHAR *prefix) {
	uint32_t mask = ntohl(mask_network_order);
	UCHAR count = 0;
	int saw_zero = 0;

	for (int bit = 31; bit >= 0; --bit) {
		int set = (mask >> bit) & 1u;
		if (set && saw_zero)
			return 1;
		if (set)
			count++;
		else
			saw_zero = 1;
	}

	*prefix = count;
	return 0;
}

static int tun_assign_address(WINTUN_ADAPTER_HANDLE adapter, const TUN_CONFIG_T *config) {
	IN_ADDR address;
	IN_ADDR netmask;

	if (InetPtonA(AF_INET, config->address, &address) != 1 ||
			InetPtonA(AF_INET, config->netmask, &netmask) != 1) {
		log_msg(ERROR_MSG, OTHER_RT, "Invalid TUN IPv4 address or netmask");
		return 1;
	}

	UCHAR prefix = 0;
	if (tun_mask_to_prefix(netmask.S_un.S_addr, &prefix) != 0) {
		log_msg(ERROR_MSG, OTHER_RT, "Invalid TUN netmask");
		return 1;
	}

	MIB_UNICASTIPADDRESS_ROW row;
	InitializeUnicastIpAddressEntry(&row);
	WintunGetAdapterLUID(adapter, &row.InterfaceLuid);
	row.Address.Ipv4.sin_family = AF_INET;
	row.Address.Ipv4.sin_addr = address;
	row.OnLinkPrefixLength = prefix;
	row.DadState = IpDadStatePreferred;

	DWORD result = CreateUnicastIpAddressEntry(&row);
	if (result != NO_ERROR && result != ERROR_OBJECT_ALREADY_EXISTS) {
		log_msg(ERROR_MSG, OTHER_RT, "Could not assign TUN IPv4 address");
		return 1;
	}

	MIB_IPINTERFACE_ROW ifrow;
	InitializeIpInterfaceEntry(&ifrow);
	ifrow.Family = AF_INET;
	ifrow.InterfaceLuid = row.InterfaceLuid;
	DWORD get_result = GetIpInterfaceEntry(&ifrow);
	if (get_result == NO_ERROR) {
		ifrow.NlMtu = TUN_INTERFACE_MTU;
		ifrow.SitePrefixLength = 0;
		DWORD set_result = SetIpInterfaceEntry(&ifrow);
		if (set_result != NO_ERROR) {
			log_msg(ERROR_MSG, OTHER_RT, "Could not set TUN MTU (Windows error %lu)",
					(unsigned long)set_result);
			return 1;
		}
	} else {
		log_msg(ERROR_MSG, OTHER_RT, "Could not query TUN interface for MTU (Windows error %lu)",
				(unsigned long)get_result);
		return 1;
	}

	return 0;
}

TUN_DEVICE_T *tun_open(const TUN_CONFIG_T *config) {
	if (config == NULL || tun_load_wintun() != 0) {
		log_msg(ERROR_MSG, OTHER_RT, "Could not load wintun.dll");
		return NULL;
	}

	TUN_DEVICE_T *dev = calloc(1, sizeof(*dev));
	if (dev == NULL)
		return NULL;

	const char *name = config->ifname != NULL ? config->ifname : "sencd";
	strncpy(dev->name, name, sizeof(dev->name) - 1);

	WCHAR wide_name[128];
	tun_name_to_wide(dev->name, wide_name, 128);

	dev->adapter = WintunCreateAdapter(wide_name, L"sencd", NULL);
	if (dev->adapter == NULL) {
		log_msg(ERROR_MSG, OTHER_RT, "Could not create Wintun adapter");
		free(dev);
		return NULL;
	}

	if (tun_assign_address(dev->adapter, config) != 0) {
		WintunCloseAdapter(dev->adapter);
		free(dev);
		return NULL;
	}

	dev->session = WintunStartSession(dev->adapter, WINTUN_MIN_RING_CAPACITY * 32);
	if (dev->session == NULL) {
		log_msg(ERROR_MSG, OTHER_RT, "Could not start Wintun session");
		WintunCloseAdapter(dev->adapter);
		free(dev);
		return NULL;
	}

	log_msg(INFO_MSG, OTHER_RT, "TUN interface %s up (%s)", dev->name, config->address);

	return dev;
}

ssize_t tun_read(TUN_DEVICE_T *dev, uint8_t *buffer, size_t buffer_size) {
	if (dev == NULL || buffer == NULL)
		return -1;

	DWORD packet_size = 0;
	BYTE *packet = WintunReceivePacket(dev->session, &packet_size);
	if (packet == NULL) {
		DWORD error = GetLastError();
		if (error == ERROR_NO_MORE_ITEMS)
			return 0;
		if (error == ERROR_HANDLE_EOF)
			return -1;

		log_msg(ERROR_MSG, OTHER_RT, "Wintun packet read failed (Windows error %lu)", (unsigned long)error);
		return -1;
	}

	if (packet_size > buffer_size) {
		WintunReleaseReceivePacket(dev->session, packet);
		SetLastError(ERROR_INSUFFICIENT_BUFFER);
		return -1;
	}

	memcpy(buffer, packet, packet_size);
	WintunReleaseReceivePacket(dev->session, packet);
	return (ssize_t)packet_size;
}

ssize_t tun_write(TUN_DEVICE_T *dev, const uint8_t *buffer, size_t length) {
	if (dev == NULL || buffer == NULL || length == 0 || length > WINTUN_MAX_IP_PACKET_SIZE)
		return -1;

	BYTE *packet = WintunAllocateSendPacket(dev->session, (DWORD)length);
	if (packet == NULL) {
		DWORD error = GetLastError();
		if (error == ERROR_BUFFER_OVERFLOW)
			return 0;

		log_msg(ERROR_MSG, OTHER_RT, "Could not allocate Wintun send packet");
		return -1;
	}

	memcpy(packet, buffer, length);
	WintunSendPacket(dev->session, packet);
	return (ssize_t)length;
}

int tun_wait_readable(TUN_DEVICE_T *dev, int timeout_ms) {
	if (dev == NULL || dev->session == NULL)
		return -1;

	DWORD timeout = timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms;
	DWORD result = WaitForSingleObject(WintunGetReadWaitEvent(dev->session), timeout);
	if (result == WAIT_OBJECT_0)
		return 1;
	if (result == WAIT_TIMEOUT)
		return 0;

	log_msg(ERROR_MSG, OTHER_RT, "Wintun read wait failed (Windows error %lu)", (unsigned long)GetLastError());
	return -1;
}

void tun_close(TUN_DEVICE_T *dev) {
	if (dev == NULL)
		return;

	if (dev->session != NULL)
		WintunEndSession(dev->session);

	if (dev->adapter != NULL)
		WintunCloseAdapter(dev->adapter);

	free(dev);
}
