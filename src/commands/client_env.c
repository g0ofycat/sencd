#include "client_env.h"

//--============
// -- COMMANDS
//--============

static CLIENT_T *active_client = NULL;
static volatile int should_exit = 0;

static void cmd_disconnect(char **argv) {
	if (active_client == NULL || active_client->session.state != SESSION_ESTABLISHED) {
		log_msg(WARN_MSG, CLIENT_RT, "Not currently connected");
		return;
	}

	route_disable(&active_client->route);
	session_destroy(&active_client->session);
	active_client->connection.socket = SENCD_INVALID_SOCKET;
	active_client->connection.state = CONNECTION_DISCONNECTED;

	log_msg(SUCCESS_MSG, CLIENT_RT, "Disconnected from server");
	should_exit = 1;
}

//--============
// -- CONFIG
//--============

static CLIENT_COMMAND commands[] = {{"clear", NULL, cmd_clear}, {"disconnect", NULL, cmd_disconnect}};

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

	log_msg(ERROR_MSG, CLIENT_RT, "Unknown command\n");
}

/// @brief recv packets from the server
/// @param *arg
static void *client_receiver(void *arg) {
	CLIENT_T *client = (CLIENT_T *)arg;

	while (client->session.state == SESSION_ESTABLISHED) {
		PACKET packet;
		packet_init(&packet);

		if (packet_receive(client->session.socket, &packet) != 0) {
			packet_destroy(&packet);
			break;
		}

		if (packet.header.type == PACKET_DISCONNECT) {
			packet_destroy(&packet);
			log_msg(WARN_MSG, CLIENT_RT, "Server closed the connection");
			break;
		}

		packet_destroy(&packet);
	}

	if (client->session.state == SESSION_ESTABLISHED) {
		session_destroy(&client->session);
		client->connection.socket = -1;
		client->connection.state = CONNECTION_DISCONNECTED;
	}

	should_exit = 1;
	return NULL;
}

/// @brief send client packet to server
/// @param *arg
static void *client_tun_sender(void *arg) {
	uint8_t *raw = malloc(TUNNEL_PACKET_MAX_PLAINTEXT);
	uint8_t *compressed = malloc(TUNNEL_PACKET_MAX_PLAINTEXT + TUNNEL_COMPRESS_HEADER_SIZE);
	uint8_t *encoded = malloc(TUNNEL_PACKET_MAX_SIZE);
	if (raw == NULL || compressed == NULL || encoded == NULL) {
		log_msg(ERROR_MSG, CLIENT_RT, "Failed to allocate TUN sender buffers");
		free(raw);
		free(compressed);
		free(encoded);
		return NULL;
	}

	CLIENT_T *client = (CLIENT_T *)arg;
	int logged_ready = 0;
	int logged_read = 0;
	int logged_compress = 0;
	int logged_encode = 0;
	int logged_sent = 0;
	int send_errors = 0;
	log_msg(INFO_MSG, CLIENT_RT, "TUN sender thread started");

	while (client->session.state == SESSION_ESTABLISHED && platform_socket_valid(client->session.udp.socket)) {
		int ready = tun_wait_readable(client->tun, 1000);

		if (client->session.state != SESSION_ESTABLISHED || !platform_socket_valid(client->session.udp.socket))
			break;
		if (ready < 0) {
			if (!logged_ready) {
				log_msg(ERROR_MSG, CLIENT_RT, "TUN wait failed");
				logged_ready = 1;
			}
			break;
		}
		if (ready == 0)
			continue;
		if (!logged_ready) {
			log_msg(INFO_MSG, CLIENT_RT, "TUN is readable");
			logged_ready = 1;
		}

		while (client->session.state == SESSION_ESTABLISHED && platform_socket_valid(client->session.udp.socket)) {
			ssize_t received = tun_read(client->tun, raw, TUNNEL_PACKET_MAX_PLAINTEXT);
			if (received < 0) {
				if (!logged_read) {
					log_msg(ERROR_MSG, CLIENT_RT, "TUN read returned %lld", (long long)received);
					logged_read = 1;
				}
				goto sender_done;
			}
			if (received == 0)
				break;
			if (!logged_read) {
				log_msg(INFO_MSG, CLIENT_RT, "TUN read %lld bytes", (long long)received);
				logged_read = 1;
			}

			size_t compressed_len = tunnel_pipeline_compress(raw, (size_t)received, compressed, TUNNEL_PACKET_MAX_PLAINTEXT);
			if (compressed_len == 0) {
				if (!logged_compress) {
					log_msg(ERROR_MSG, CLIENT_RT, "TUN compress failed for %lld bytes", (long long)received);
					logged_compress = 1;
				}
				continue;
			}
			if (!logged_compress) {
				log_msg(INFO_MSG, CLIENT_RT, "TUN compressed %lld -> %llu bytes",
						(long long)received, (unsigned long long)compressed_len);
				logged_compress = 1;
			}

			size_t encoded_len = 0;
			if (tunnel_packet_encode(&(TUNNEL_PACKET_ENCODE_T){
						.session_id = client->session.session_id,
						.counter = client->session.crypto.tx_nonce++,
						.plaintext = compressed,
						.plaintext_len = compressed_len
						}, &client->session.crypto, encoded, &encoded_len) != 0) {
				if (!logged_encode) {
					log_msg(ERROR_MSG, CLIENT_RT, "TUN packet encode failed");
					logged_encode = 1;
				}
				continue;
			}
			if (!logged_encode) {
				log_msg(INFO_MSG, CLIENT_RT, "TUN encoded %llu bytes", (unsigned long long)encoded_len);
				logged_encode = 1;
			}

			ssize_t sent = send(client->session.udp.socket, (const char *)encoded, (int)encoded_len, 0);
			if (sent < 0) {
				if (send_errors++ < 3) {
#ifdef _WIN32
					log_msg(ERROR_MSG, CLIENT_RT, "UDP tunnel send failed (WSA error %d)", WSAGetLastError());
#else
					log_msg(ERROR_MSG, CLIENT_RT, "UDP tunnel send failed (errno %d)", errno);
#endif
				}
			} else if (!logged_sent) {
				log_msg(INFO_MSG, CLIENT_RT, "UDP tunnel sent %lld bytes", (long long)sent);
				logged_sent = 1;
			}
		}
	}

sender_done:
	free(raw);
	free(compressed);
	free(encoded);
	return NULL;
}

/// @brief recv network packets from the os to client
/// @param *arg
static void *client_udp_receiver(void *arg) {
	uint8_t *buffer = malloc(TUNNEL_PACKET_MAX_SIZE);
	uint8_t *plaintext = malloc(TUNNEL_PACKET_MAX_SIZE);
	uint8_t *decompressed = malloc(TUNNEL_PACKET_MAX_PLAINTEXT);
	if (buffer == NULL || plaintext == NULL || decompressed == NULL) {
		log_msg(ERROR_MSG, CLIENT_RT, "Failed to allocate UDP receive buffers");
		free(buffer);
		free(plaintext);
		free(decompressed);
		return NULL;
	}

	CLIENT_T *client = (CLIENT_T *)arg;
	int logged_received = 0;
	int decode_errors = 0;
	int decompress_errors = 0;
	int tun_write_errors = 0;

	while (client->session.state == SESSION_ESTABLISHED && platform_socket_valid(client->session.udp.socket)) {
		fd_set readfds;
		FD_ZERO(&readfds);
		FD_SET(client->session.udp.socket, &readfds);
		struct timeval timeout = {.tv_sec = 1, .tv_usec = 0};

		int ready = select(SENCD_SELECT_NFDS(client->session.udp.socket), &readfds, NULL, NULL, &timeout);

		if (client->session.state != SESSION_ESTABLISHED || !platform_socket_valid(client->session.udp.socket))
			break;
		if (ready <= 0)
			continue;

		while (client->session.state == SESSION_ESTABLISHED && platform_socket_valid(client->session.udp.socket)) {
			ssize_t received = recv(client->session.udp.socket, (char *)buffer, TUNNEL_PACKET_MAX_SIZE, 0);
			if (received <= 0) {
#ifdef _WIN32
				if (received < 0 && WSAGetLastError() == WSAEWOULDBLOCK)
					break;
#else
				if (received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
					break;
#endif
				break;
			}

			if (!logged_received) {
				log_msg(INFO_MSG, CLIENT_RT, "UDP tunnel received %lld bytes", (long long)received);
				logged_received = 1;
			}

			unsigned long long plaintext_len = 0;
			if (tunnel_packet_decode(buffer, (size_t)received, &client->session.crypto,
						plaintext, &plaintext_len) != 0) {
				if (decode_errors++ < 3)
					log_msg(ERROR_MSG, CLIENT_RT, "UDP tunnel packet decode failed");
				continue;
			}

			size_t final_len = tunnel_pipeline_decompress(plaintext, (size_t)plaintext_len, decompressed, TUNNEL_PACKET_MAX_PLAINTEXT);
			if (final_len == 0) {
				if (decompress_errors++ < 3)
					log_msg(ERROR_MSG, CLIENT_RT, "UDP tunnel packet decompress failed");
				continue;
			}

			if (client->tun != NULL) {
				if (tun_write(client->tun, decompressed, final_len) < 0) {
					if (tun_write_errors++ < 3)
						log_msg(ERROR_MSG, CLIENT_RT, "TUN write failed");
				}
			}
		}
	}

	free(buffer);
	free(plaintext);
	free(decompressed);
	return NULL;
}

/// @brief thread for connecting and authenticating to the server
/// @param *arg
/// @param *ip
/// @param port
static void *client_listener(void *arg) {
	CLIENT_THREAD_DATA *data = (CLIENT_THREAD_DATA *)arg;
	if (connection_connect(&data->client->connection, data->ip, data->port) == 0) {
		unsigned char trusted_key[CRYPTO_PUBLIC_KEY_SIZE];
		char path[PATH_MAX];
		int has_trusted = crypto_config_path("server_trusted.key", path, sizeof(path)) == 0 &&
			crypto_trust_key_load(path, trusted_key) == 0;

		session_create(
				&data->client->session,
				SESSION_CLIENT,
				data->client->connection.socket,
				data->ip,
				&data->client->identity,
				has_trusted ? trusted_key : NULL);

		if (session_client_connect(&data->client->session) == 0) {
			log_msg(SUCCESS_MSG, CLIENT_RT, "Secure session created, now starting UDP tunnel...");

			uint8_t octet = data->client->session.tunnel_ip_octet;
			if (octet < 2 || octet > 254)
				octet = 2;
			char assigned_ip[INET_ADDRSTRLEN];
			snprintf(assigned_ip, sizeof(assigned_ip), "10.8.0.%u", (unsigned)octet);
			TUN_CONFIG_T tun_config = {
				.address = assigned_ip,
				.netmask = DEFAULT_NETMASK,
				.ifname = CLIENT_TUN_INTERFACE_NAME
			};
			data->client->tun = tun_open(&tun_config);
			if (data->client->tun == NULL) {
				log_msg(ERROR_MSG, CLIENT_RT, "Failed to open TUN device, are you running this command with root privileges?");
				data->connection_status = 1;
				return NULL;
			}

			if (udp_tunnel_client_open(&data->client->session.udp, data->ip, data->port) == 0) {
				if (route_enable(&data->client->route, data->ip, CLIENT_TUN_INTERFACE_NAME,
							SERVER_DEFAULT_VNI) != 0)
					log_msg(WARN_MSG, CLIENT_RT, "Connected, but full-tunnel routing was not enabled");

				thread_t udp_receiver;
				thread_create(&udp_receiver, client_udp_receiver, data->client);
				thread_detach(udp_receiver);

				thread_t tun_sender;
				thread_create(&tun_sender, client_tun_sender, data->client);
				thread_detach(tun_sender);
			} else {
				log_msg(ERROR_MSG, CLIENT_RT, "Failed to open UDP tunnel");
				data->connection_status = 1;
			}
		} else {
			log_msg(ERROR_MSG, CLIENT_RT, "Handshake Failed");
			data->connection_status = 1;
		}
	} else {
		log_msg(ERROR_MSG, CLIENT_RT, "Connection Failed");
		data->connection_status = 1;
	}

	return NULL;
}

int client_controller_connect(const char *ip, uint16_t port) {
	CLIENT_T *client = active_client;
	if (client == NULL) {
		client = calloc(1, sizeof(*client));
		if (client == NULL)
			return 1;
		active_client = client;
	}

	should_exit = 0;
	connection_init(&client->connection);
	session_init(&client->session, SESSION_CLIENT);
	route_manager_init(&client->route);
	client->tun = NULL;

	if (!client->identity_loaded) {
		memset(&client->identity, 0, sizeof(client->identity));
		char identity_path[PATH_MAX];
		if (crypto_config_path("client_identity.key", identity_path, sizeof(identity_path)) != 0 ||
				crypto_identity_load_or_create(&client->identity, identity_path) != 0) {
			log_msg(ERROR_MSG, CLIENT_RT, "Failed to load or create client identity");
			return 1;
		}
		client->identity_loaded = 1;
	}

	CLIENT_THREAD_DATA data = {
		.client = client,
		.argv = NULL,
		.ip = ip,
		.argc = 0,
		.port = port,
		.connection_status = 0
	};

	thread_t listener;
	if (thread_create(&listener, client_listener, &data) != 0)
		return 1;
	thread_join(listener, NULL);

	if (data.connection_status != 0) {
		tun_close(client->tun);
		connection_disconnect(&client->connection);
		return 1;
	}

	thread_t receiver;
	thread_create(&receiver, client_receiver, client);
	thread_detach(receiver);
	return 0;
}

void client_controller_disconnect(void) {
	if (active_client == NULL)
		return;

	route_disable(&active_client->route);
	session_destroy(&active_client->session);
	tun_close(active_client->tun);
	active_client->tun = NULL;
	if (active_client->connection.state != CONNECTION_DISCONNECTED)
		connection_disconnect(&active_client->connection);
	should_exit = 1;
}

void client_controller_cleanup(void) {
	client_controller_disconnect();
}

//--============
// -- LOGIC
//--============

void start_client_environment(int argc, char *argv[]) {
	int gui_worker = argc > 4 && strcmp(argv[4], "--gui-worker") == 0;
	CLIENT_T client;
	active_client = &client;
	connection_init(&client.connection);
	session_init(&client.session, SESSION_CLIENT);

	route_manager_init(&client.route);
	client.tun = NULL;
	memset(&client.identity, 0, sizeof(client.identity));
	char identity_path[PATH_MAX];
	if (crypto_config_path("client_identity.key", identity_path, sizeof(identity_path)) != 0 ||
			crypto_identity_load_or_create(&client.identity, identity_path) != 0) {
		log_msg(ERROR_MSG, CLIENT_RT, "Failed to load or create client identity");
		return;
	}

	thread_t listener;

	CLIENT_THREAD_DATA data = {
		.client = &client,
		.argv = argv,
		.ip = CLIENT_DEFAULT_IP,
		.argc = argc,
		.port = CLIENT_DEFAULT_PORT,
		.connection_status = 0
	};

	if (argc > 2)
		data.ip = argv[2];

	if (argc > 3)
		data.port = (uint16_t)atoi(argv[3]);

	thread_create(&listener, client_listener, &data);
	thread_join(listener, NULL);

	if (data.connection_status != 0) {
		tun_close(client.tun);
		return;
	}

	if (gui_worker) {
		printf("SENCD_GUI_CONNECTED\n");
		fflush(stdout);
	}

	thread_t receiver;
	thread_create(&receiver, client_receiver, &client);
	thread_detach(receiver);

	char input[256];

	if (!gui_worker) {
		printf(SHELL_PREFIX);
		fflush(stdout);
	}

	while (!should_exit) {
#ifdef _WIN32
		DWORD wait = WaitForSingleObject(GetStdHandle(STD_INPUT_HANDLE), 1000);
		if (should_exit)
			break;
		if (wait != WAIT_OBJECT_0)
			continue;
#else
		fd_set readfds;
		FD_ZERO(&readfds);
		FD_SET(STDIN_FILENO, &readfds);
		struct timeval timeout = {.tv_sec = 1, .tv_usec = 0};

		int ready = select(STDIN_FILENO + 1, &readfds, NULL, NULL, &timeout);

		if (should_exit)
			break;

		if (ready <= 0)
			continue;
#endif

		if (fgets(input, sizeof(input), stdin) == NULL)
			break;

		input[strcspn(input, "\n")] = 0;
		execute_command(input);

		if (should_exit)
			break;

		if (!gui_worker) {
			printf(SHELL_PREFIX);
			fflush(stdout);
		}
	}

	route_disable(&client.route);
	if (client.connection.state != CONNECTION_DISCONNECTED)
		connection_disconnect(&client.connection);
	tun_close(client.tun);
}
