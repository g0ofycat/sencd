#include "session_manager.h"

//--============
// -- LOGIC
//--============

int session_manager_init(SESSION_MANAGER_T *manager) {
	memset(manager->sessions, 0, sizeof(manager->sessions));
	manager->session_count = 0;
	thread_mutex_init(&manager->lock);
	manager->udp_socket = SENCD_INVALID_SOCKET;
	memset(&manager->identity, 0, sizeof(manager->identity));

	char path[PATH_MAX];
	if (crypto_config_path("server_identity.key", path, sizeof(path)) != 0 ||
			crypto_identity_load_or_create(&manager->identity, path) != 0) {
		log_msg(ERROR_MSG, SERVER_RT, "Failed to load or create server identity");
		return 1;
	}

	TUN_CONFIG_T tun_config = {.address = SERVER_DEFAULT_VNI, .netmask = DEFAULT_NETMASK, .ifname = SERVER_TUN_INTERFACE_NAME};
	manager->tun = tun_open(&tun_config);
	if (manager->tun == NULL) {
		log_msg(ERROR_MSG, SERVER_RT, "Failed to open TUN device. Are you running with root privileges?");
		return 1;
	}

	return 0;
}

SESSION_T *session_manager_connect(SESSION_MANAGER_T *manager,
		SESSION_ROLE_T role, socket_t socket,
		const char *ip) {
	SESSION_T *session = malloc(sizeof(*session));

	if (session == NULL) {
		platform_socket_close(socket);
		return NULL;
	}

	if (session_create(session, role, socket, ip, &manager->identity, NULL) != 0) {
		platform_socket_close(socket);
		free(session);
		return NULL;
	}

	if (session_manager_add(manager, session) != 0) {
		session_destroy(session);
		free(session);
		return NULL;
	}

	if (session_server_connect(session) != 0) {
		session_manager_remove(manager, session->session_id);
		return NULL;
	}

	return session;
}

void session_manager_disconnect_all(SESSION_MANAGER_T *manager) {
	thread_mutex_lock(&manager->lock);

	for (uint32_t i = 0; i < MAX_SESSIONS; i++) {
		SESSION_T *session = manager->sessions[i];
		if (session != NULL) {
			PACKET notice = packet_construct(
					(PACKET_CONSTRUCTOR_T){
					.header_type = PACKET_DISCONNECT,
					.header_version = session->protocol_version,
					.payload = NULL,
					.payload_length = 0
					}
					);

			packet_send(session->socket, &notice);
			packet_destroy(&notice);

			session_destroy(session);
			free(session);
			manager->sessions[i] = NULL;
		}
	}

	manager->session_count = 0;
	thread_mutex_unlock(&manager->lock);

	tun_close(manager->tun);
	manager->tun = NULL;
}

int session_manager_add(SESSION_MANAGER_T *manager, SESSION_T *session) {
	thread_mutex_lock(&manager->lock);

	for (uint32_t i = 0; i < MAX_SESSIONS && i + 2 <= 254; i++) {
		if (manager->sessions[i] == NULL) {
			session->tunnel_ip_octet = (uint8_t)(i + 2);
			manager->sessions[i] = session;
			manager->session_count++;

			thread_mutex_unlock(&manager->lock);
			return 0;
		}
	}

	thread_mutex_unlock(&manager->lock);

	return 1;
}

int session_manager_remove(SESSION_MANAGER_T *manager, uint64_t session_id) {
	thread_mutex_lock(&manager->lock);

	for (uint32_t i = 0; i < MAX_SESSIONS; i++) {
		SESSION_T *session = manager->sessions[i];
		if (session != NULL && session->session_id == session_id) {
			session_destroy(session);
			free(session);

			manager->sessions[i] = NULL;
			manager->session_count--;

			thread_mutex_unlock(&manager->lock);
			return 0;
		}
	}

	thread_mutex_unlock(&manager->lock);

	return 1;
}

SESSION_T *session_manager_get(SESSION_MANAGER_T *manager,
		uint64_t session_id) {
	thread_mutex_lock(&manager->lock);

	for (uint32_t i = 0; i < MAX_SESSIONS; i++) {
		SESSION_T *session = manager->sessions[i];
		if (session != NULL && session->session_id == session_id) {
			thread_mutex_unlock(&manager->lock);
			return session;
		}
	}

	thread_mutex_unlock(&manager->lock);

	return NULL;
}

static void session_manager_prune_dead(SESSION_MANAGER_T *manager) {
	for (uint32_t i = 0; i < MAX_SESSIONS; i++) {
		SESSION_T *session = manager->sessions[i];
		if (session == NULL)
			continue;

		if (platform_socket_alive(session->socket))
			continue;

		session_manager_remove(manager, session->session_id);
	}
}

int session_manager_udp_bind(SESSION_MANAGER_T *manager, uint16_t port) {
	manager->udp_socket = socket(AF_INET, SOCK_DGRAM, 0);
	if (!platform_socket_valid(manager->udp_socket)) {
		log_msg(ERROR_MSG, SERVER_RT, "Failed to create UDP tunnel socket");
		return 1;
	}

	int opt = 1;
	setsockopt(manager->udp_socket, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

	int buf = 4 * 1024 * 1024;
	setsockopt(manager->udp_socket, SOL_SOCKET, SO_RCVBUF, (const char *)&buf, sizeof(buf));
	setsockopt(manager->udp_socket, SOL_SOCKET, SO_SNDBUF, (const char *)&buf, sizeof(buf));
	platform_socket_set_nonblocking(manager->udp_socket);

	struct sockaddr_in addr = {0};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(port);

	if (bind(manager->udp_socket, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		log_msg(ERROR_MSG, SERVER_RT, "Failed to bind UDP tunnel socket");
		platform_socket_close(manager->udp_socket);
		manager->udp_socket = SENCD_INVALID_SOCKET;
		return 1;
	}

	return 0;
}

void *session_manager_udp_listener(void *arg) {
	uint8_t *buffer = malloc(TUNNEL_PACKET_MAX_SIZE);
	uint8_t *plaintext = malloc(TUNNEL_PACKET_MAX_SIZE);
	uint8_t *decompressed = malloc(TUNNEL_PACKET_MAX_PLAINTEXT);
	if (buffer == NULL || plaintext == NULL || decompressed == NULL) {
		log_msg(ERROR_MSG, SERVER_RT, "Failed to allocate UDP receive buffers");
		free(buffer);
		free(plaintext);
		free(decompressed);
		return NULL;
	}

	SESSION_MANAGER_T *manager = (SESSION_MANAGER_T *)arg;

	while (platform_socket_valid(manager->udp_socket)) {
		fd_set readfds;
		FD_ZERO(&readfds);
		FD_SET(manager->udp_socket, &readfds);
		struct timeval timeout = {.tv_sec = 1, .tv_usec = 0};

		int ready = select(SENCD_SELECT_NFDS(manager->udp_socket), &readfds, NULL, NULL, &timeout);

		if (!platform_socket_valid(manager->udp_socket))
			break;
		if (ready <= 0)
			continue;

		while (platform_socket_valid(manager->udp_socket)) {
			struct sockaddr_in from = {0};
			socklen_t from_len = sizeof(from);

			ssize_t received = recvfrom(manager->udp_socket, (char *)buffer, TUNNEL_PACKET_MAX_SIZE, 0,
					(struct sockaddr *)&from, &from_len);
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

			uint64_t session_id;
			if (tunnel_packet_peek_session_id(buffer, (size_t)received, &session_id) != 0)
				continue;

			thread_mutex_lock(&manager->lock);
			SESSION_T *session = NULL;
			for (uint32_t i = 0; i < MAX_SESSIONS; i++) {
				SESSION_T *candidate = manager->sessions[i];
				if (candidate != NULL && candidate->session_id == session_id &&
						candidate->state == SESSION_ESTABLISHED) {
					session = candidate;
					break;
				}
			}
			if (session == NULL) {
				thread_mutex_unlock(&manager->lock);
				continue;
			}

			session->udp.peer_addr = from;
			session->udp.peer_known = 1;
			CRYPTO_CONTEXT_T crypto = session->crypto;
			thread_mutex_unlock(&manager->lock);

			unsigned long long plaintext_len = 0;
			if (tunnel_packet_decode(buffer, (size_t)received, &crypto,
						plaintext, &plaintext_len) != 0)
				continue;

			size_t final_len = tunnel_pipeline_decompress(plaintext, (size_t)plaintext_len, decompressed, TUNNEL_PACKET_MAX_PLAINTEXT);
			if (final_len == 0)
				continue;

			if (manager->tun != NULL) {
				tun_write(manager->tun, decompressed, final_len);
			}
		}
	}

	free(buffer);
	free(plaintext);
	free(decompressed);
	return NULL;
}

void *session_manager_tun_sender(void *arg) {
	SESSION_MANAGER_T *manager = (SESSION_MANAGER_T *)arg;
	if (manager->tun == NULL) {
		force_logs = 1;
		log_msg(ERROR_MSG, SERVER_RT, "TUN device unavailable, tunnel sender thread exiting. Are you running this command with root privileges?");
		force_logs = 0;
		return NULL;
	}

	uint8_t *raw = malloc(TUNNEL_PACKET_MAX_PLAINTEXT);
	uint8_t *compressed = malloc(TUNNEL_PACKET_MAX_PLAINTEXT + TUNNEL_COMPRESS_HEADER_SIZE);
	uint8_t *encoded = malloc(TUNNEL_PACKET_MAX_SIZE);
	if (raw == NULL || compressed == NULL || encoded == NULL) {
		force_logs = 1;
		log_msg(ERROR_MSG, SERVER_RT, "Failed to allocate TUN sender buffers");
		force_logs = 0;
		free(raw);
		free(compressed);
		free(encoded);
		return NULL;
	}

	while (platform_socket_valid(manager->udp_socket)) {
		int ready = tun_wait_readable(manager->tun, 1000);

		if (!platform_socket_valid(manager->udp_socket))
			break;
		if (ready <= 0) {
			session_manager_prune_dead(manager);
			continue;
		}

		while (platform_socket_valid(manager->udp_socket)) {
			ssize_t received = tun_read(manager->tun, raw, TUNNEL_PACKET_MAX_PLAINTEXT);
			if (received < 0)
				goto tun_sender_done;
			if (received == 0)
				break;
			if (received < 20 || (raw[0] >> 4) != 4)
				continue;

			size_t compressed_len = tunnel_pipeline_compress(raw, (size_t)received, compressed, TUNNEL_PACKET_MAX_PLAINTEXT);
			if (compressed_len == 0)
				continue;

			uint8_t dest_octet = raw[19];
			thread_mutex_lock(&manager->lock);
			SESSION_T *target = NULL;
			for (uint32_t i = 0; i < MAX_SESSIONS; i++) {
				SESSION_T *s = manager->sessions[i];
				if (s != NULL && s->state == SESSION_ESTABLISHED && s->udp.peer_known &&
						s->tunnel_ip_octet == dest_octet) {
					target = s;
					break;
				}
			}

			if (target == NULL) {
				thread_mutex_unlock(&manager->lock);
				continue;
			}

			struct sockaddr_in peer = target->udp.peer_addr;
			uint64_t session_id = target->session_id;
			uint64_t counter = target->crypto.tx_nonce++;
			CRYPTO_CONTEXT_T crypto = target->crypto;
			thread_mutex_unlock(&manager->lock);

			size_t encoded_len = 0;
			if (tunnel_packet_encode(&(TUNNEL_PACKET_ENCODE_T){
					.session_id = session_id,
					.counter = counter,
					.plaintext = compressed,
					.plaintext_len = compressed_len
					}, &crypto, encoded, &encoded_len) != 0)
				continue;

			sendto(manager->udp_socket, (const char *)encoded, (int)encoded_len, 0,
					(struct sockaddr *)&peer, sizeof(peer));
		}
	}

tun_sender_done:
	free(raw);
	free(compressed);
	free(encoded);
	return NULL;
}
