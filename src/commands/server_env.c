#include "server_env.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>

static void server_warn_ip_forwarding(void) {
	FILE *fp = fopen("/proc/sys/net/ipv4/ip_forward", "r");
	if (fp == NULL)
		return;

	int enabled = 0;
	if (fscanf(fp, "%d", &enabled) == 1 && enabled != 1)
		log_msg(WARN_MSG, SERVER_RT,
				"IP forwarding is disabled; enable net.ipv4.ip_forward and NAT (see README) for internet access");
	fclose(fp);
}
#endif

//--============
// -- COMMANDS
//--============

static SERVER_T *active_server = NULL;
static volatile sig_atomic_t shutdown_requested = 0;

static void handle_shutdown_signal(int sig) {
	(void)sig;
	shutdown_requested = 1;
}

static void cmd_shutdown(char **argv) {
	force_logs = 1;
	if (active_server == NULL || !active_server->running) {
		log_msg(WARN_MSG, SERVER_RT, "Server is not running");
		return;
	}

	log_msg(INFO_MSG, SERVER_RT, "Shutdown requested");
	force_logs = 0;
	shutdown_requested = 1;
}

//--============
// -- CONFIG
//--============

static SERVER_COMMAND commands[] = {{"idle", NULL, idle_mode}, {"clear", NULL, cmd_clear}, {"shutdown", NULL, cmd_shutdown}};

//--============
// -- PRIVATE
//--============

static const int command_count = sizeof(commands) / sizeof(commands[0]);

/// @brief exec func mapped to cmd
/// @param *input
static void execute_command(char *input) {
	for (int i = 0; i < command_count; i++) {
		if (strcmp(input, commands[i].command) == 0) {
			commands[i].function(commands[i].argv);
			return;
		}
	}

	force_logs = 1;
	log_msg(ERROR_MSG, SERVER_RT, "Unknown command\n");
	force_logs = 0;
}

/// @brief thread for listening to clients
/// @param *arg
static void *server_listener(void *arg) {
	SERVER_LISTENER_DATA *listener = arg;
	while (listener->server->running) {
		fd_set readfds;
		FD_ZERO(&readfds);
		FD_SET(listener->server->socket, &readfds);
		struct timeval timeout = {.tv_sec = 1, .tv_usec = 0};
		int ready = select(SENCD_SELECT_NFDS(listener->server->socket), &readfds, NULL, NULL, &timeout);

		if (!listener->server->running)
			break;

		if (ready < 0) {
#ifdef _WIN32
			if (WSAGetLastError() == WSAEINTR)
				continue;
#else
			if (errno == EINTR)
				continue;
#endif
			break;
		}
		if (ready == 0)
			continue;

		char client_ip[INET_ADDRSTRLEN];
		socket_t client = server_accept(listener->server, client_ip, sizeof(client_ip));
		if (!platform_socket_valid(client))
			continue;

		session_manager_connect(
				listener->session_manager,
				SESSION_SERVER,
				client,
				client_ip);
	}

	return NULL;
}

//--============
// -- LOGIC
//--============

void start_server_environment(int argc, char *argv[]) {
	SERVER_T server;
	active_server = &server;
	server_init(&server);
	force_logs = 1;

	uint16_t port = SERVER_DEFAULT_PORT;

	if (argc > 2)
		port = (uint16_t)atoi(argv[2]);

	if (server_start(&server, port) != 0) {
		force_logs = 0;
		return;
	}

	SESSION_MANAGER_T session_manager;
	if (session_manager_init(&session_manager) != 0) {
		log_msg(ERROR_MSG, SERVER_RT, "Failed to initialize session manager");
		force_logs = 0;
		server_shutdown(&server);
		thread_mutex_destroy(&session_manager.lock);
		return;
	}

	if (session_manager_udp_bind(&session_manager, port) != 0) {
		log_msg(ERROR_MSG, SERVER_RT, "Failed to start UDP tunnel listener");
		force_logs = 0;
		server_shutdown(&server);
		thread_mutex_destroy(&session_manager.lock);
		return;
	}

#ifndef _WIN32
	server_warn_ip_forwarding();
#endif

	force_logs = 0;

	thread_t udp_thread;
	thread_create(&udp_thread, session_manager_udp_listener, &session_manager);

	thread_t tun_sender_thread;
	thread_create(&tun_sender_thread, session_manager_tun_sender, &session_manager);

	SERVER_LISTENER_DATA listener_data = {
		.server = &server,
		.session_manager = &session_manager
	};

	thread_t listener_thread;

	thread_create(&listener_thread, server_listener, &listener_data);

	char input[256];

	signal(SIGINT, handle_shutdown_signal);
	signal(SIGTERM, handle_shutdown_signal);

	while (!shutdown_requested) {
		printf(SHELL_PREFIX);
		fflush(stdout);

		if (fgets(input, sizeof(input), stdin) == NULL) {
			if (shutdown_requested)
				break;
			/* No controlling terminal / stdin closed: run as daemon until signaled. */
			while (!shutdown_requested) {
#ifdef _WIN32
				Sleep(1000);
#else
				sleep(1);
#endif
			}
			break;
		}

		input[strcspn(input, "\n")] = 0;
		execute_command(input);
	}

	server_shutdown(&server);
	thread_join(listener_thread, NULL);

	platform_socket_close(session_manager.udp_socket);
	session_manager.udp_socket = SENCD_INVALID_SOCKET;
	thread_join(udp_thread, NULL);
	thread_join(tun_sender_thread, NULL);

	session_manager_disconnect_all(&session_manager);
	thread_mutex_destroy(&session_manager.lock);
}
