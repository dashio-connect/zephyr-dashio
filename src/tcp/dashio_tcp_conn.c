/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
#include <stdio.h>
#include <dashio_tcp_conn.h>
#include <dashio_internals.h>
#include <dashio_led.h>
#include <dashio_network.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/slist.h>
#include <zephyr/net/mdns_responder.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>

LOG_MODULE_REGISTER(dashio_tcp_conn, CONFIG_DASHIO_TCP_LOG_LEVEL);

// Client connection structure
struct tcp_client {
	sys_snode_t node;           // For linked list
	int socket_fd;              // Client socket
	dashio_rx_message_t parser; // Per-client parser
	bool active;                // Connection state
	struct sockaddr_in addr;    // Client address (for debugging)
};

// Global state
static struct tcp_client tcp_clients[CONFIG_DASHIO_TCP_MAX_CLIENTS];
static sys_slist_t active_clients = SYS_SLIST_STATIC_INIT(&active_clients);
static struct k_mutex clients_mutex;
static K_SEM_DEFINE(client_added, 0, 1); // Wakes the receive thread for a new client
static int server_socket_fd = -1;

#define TCP_ENABLED BIT(0)
#define TCP_NET_UP  BIT(1) /* An interface has an address: nothing to bind to without one */
#define TCP_RUN     (TCP_ENABLED | TCP_NET_UP)

static bool tcp_wanted = true; // tcp_set_enabled(), which may come before tcp_conn_init()
static K_EVENT_DEFINE(tcp_state); // dashio_tcp_enable()

DNS_SD_REGISTER_TCP_SERVICE(dashio_service, CONFIG_NET_HOSTNAME, "_DashIO", "local",
			    DNS_SD_EMPTY_TXT, CONFIG_DASHIO_TCP_PORT);

K_THREAD_STACK_DEFINE(tcp_task_stack_area, CONFIG_DASHIO_TCP_RX_STACK_SIZE);
K_THREAD_STACK_DEFINE(tcp_accept_stack_area, CONFIG_DASHIO_TCP_CONNECT_STACK_SIZE);
K_THREAD_STACK_DEFINE(tcp_zbus_stack_area, CONFIG_DASHIO_TCP_TX_STACK_SIZE);

struct k_thread tcp_zbus_thread_data;
struct k_thread tcp_task_thread_data;
struct k_thread tcp_accept_thread_data;

DASHIO_TX_QUEUE_DEFINE(tcp_tx_queue, DASHIO_TCP_CONN_BIT);

void tcp_thread_function(void *p1, void *p2, void *p3);
void tcp_accept_thread_function(void *p1, void *p2, void *p3);

static k_tid_t tcp_task_tid = 0;
static k_tid_t tcp_accept_tid = 0;
static k_tid_t tcp_zbus_tid = 0;

// Find client by socket fd
static struct tcp_client *find_client_by_socket(int socket_fd)
{
	struct tcp_client *client;
	SYS_SLIST_FOR_EACH_CONTAINER(&active_clients, client, node) {
		if (client->socket_fd == socket_fd) {
			return client;
		}
	}
	return NULL;
}

// Add new client
static struct tcp_client *add_client(int socket_fd, struct sockaddr_in *addr)
{
	k_mutex_lock(&clients_mutex, K_FOREVER);

	// Find available slot
	for (size_t i = 0; i < ARRAY_SIZE(tcp_clients); i++) {
		if (!tcp_clients[i].active) {
			tcp_clients[i].socket_fd = socket_fd;
			tcp_clients[i].active = true;
			tcp_clients[i].addr = *addr;

			dashio_rx_message_init(&tcp_clients[i].parser);
			dashio_conn_tcp_init(&tcp_clients[i].parser.dashio_connection, socket_fd);
			sys_slist_append(&active_clients, &tcp_clients[i].node);
			k_sem_give(&client_added);

			k_mutex_unlock(&clients_mutex);
			dashio_led_connected(DASHIO_LED_TCP);
			dashio_app_event(DASHIO_APP_EVT_TCP_CONNECTED,
					 &tcp_clients[i].parser.dashio_connection, 0);
			LOG_INF("Added TCP client %zu (socket %d)", i, socket_fd);
			return &tcp_clients[i];
		}
	}

	k_mutex_unlock(&clients_mutex);
	LOG_WRN("No available client slots");
	return NULL;
}

// Remove client
static void remove_client(int socket_fd)
{
	k_mutex_lock(&clients_mutex, K_FOREVER);

	struct tcp_client *client = find_client_by_socket(socket_fd);
	if (client) {
		sys_slist_remove(&active_clients, NULL, &client->node);
		dashio_rx_message_free(&client->parser);
		zsock_close(client->socket_fd);
		client->active = false;
		dashio_led_disconnected(DASHIO_LED_TCP);
		dashio_app_event(DASHIO_APP_EVT_TCP_DISCONNECTED, &client->parser.dashio_connection, 0);
		LOG_INF("Removed TCP client (socket %d)", socket_fd);
	}

	k_mutex_unlock(&clients_mutex);
}

// Process received data for a specific client
int tcp_rx_msg(int tcp_socket_fd, const char *tcp_message, uint16_t tcp_message_len)
{
	struct tcp_client *client = find_client_by_socket(tcp_socket_fd);
	if (!client) {
		LOG_WRN("Unknown client socket %d", tcp_socket_fd);
		return -ENOENT;
	}

	return dashio_rx_feed(&client->parser, tcp_message, tcp_message_len);
}

/* A send failed because the client has gone: expected, as clients come and go */
static bool client_gone(int err)
{
	return err == -ENOTCONN || err == -EBADF || err == -EPIPE || err == -ECONNRESET;
}

int tcp_send_message_chunk(int tcp_socket_fd, const char *chunk, uint16_t chunk_len)
{
	int err;
	int retry_count = 0;
	const int max_retries = 5;

	do {
		err = zsock_send(tcp_socket_fd, chunk, chunk_len, 0);

		if (err < 0) {
			err = -errno;
			if (err == -EAGAIN || err == -EWOULDBLOCK) {
				retry_count++;
				if (retry_count < max_retries) {
					LOG_WRN("TCP buffers full, retry %d/%d", retry_count,
						max_retries);
					k_msleep(100 * retry_count);
				} else {
					LOG_ERR("Failed to send chunk after %d retries",
						max_retries);
					return err;
				}
			} else {
				if (!client_gone(err)) {
					LOG_ERR("Failed to send TCP, err: %d", err);
				}
				return err;
			}
		} else if (err != chunk_len) {
			LOG_ERR("Partial send: %d/%d bytes", err, chunk_len);
			return -EIO;
		}
	} while (err < 0 && (err == -EAGAIN || err == -EWOULDBLOCK) && retry_count < max_retries);

	return 0;
}

int tcp_send_chunky_message(int tcp_socket_fd, const char *message, uint16_t message_length)
{
	if (message == NULL || message_length == 0) {
		return -EINVAL;
	}
	int ret;

	if (message_length <= CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH) {
		// Single message
		ret = tcp_send_message_chunk(tcp_socket_fd, message, message_length);
		if (ret != 0) {
			return ret;
		}
		LOG_DBG("--> TCP Sent Length: %d bytes to socket %d", message_length,
			tcp_socket_fd);
		return 0;
	} else {
		// Multiple chunks - send directly from original buffer
		int start = 0;
		int chunk_num = 0;

		while (start < message_length) {
			int chunk_size =
				(message_length - start > CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH)
					? CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH
					: (message_length - start);

			ret = tcp_send_message_chunk(tcp_socket_fd, message + start, chunk_size);
			if (ret != 0) {
				return ret;
			}

			start += chunk_size;
			chunk_num++;
		}
	}
	LOG_DBG("--> TCP Sent Length: %d bytes to socket %d", message_length, tcp_socket_fd);
	return 0;
}

static void tcp_send_to_all(const char *message, uint16_t message_length)
{
	k_mutex_lock(&clients_mutex, K_FOREVER);

	struct tcp_client *client;
	SYS_SLIST_FOR_EACH_CONTAINER(&active_clients, client, node) {
		if (client->active) {
			int ret =
				tcp_send_chunky_message(client->socket_fd, message, message_length);
			if (ret != 0 && !client_gone(ret)) {
				LOG_ERR("Failed to send to client socket %d: %d", client->socket_fd,
					ret);
			}
		}
	}
	k_mutex_unlock(&clients_mutex);
}

/* Send an outbound message over TCP */
static void tcp_send_tx_buf(struct net_buf *buf)
{
	const struct dashio_tx_meta *meta = dashio_tx_meta(buf);

	dashio_led_traffic(DASHIO_LED_TCP);
	if (meta->to.connection == DASHIO_ALL_CONN) {
		tcp_send_to_all((const char *)buf->data, buf->len);
	} else {
		int ret = tcp_send_chunky_message(meta->to.connection_id.tcp_socket_fd,
						  (const char *)buf->data, buf->len);
		if (ret != 0 && !client_gone(ret)) {
			LOG_ERR("Failed to send TCP message err: %d", ret);
		}
	}
}

/* TCP accept thread - handles new client connections */
/* Open the listening socket on CONFIG_DASHIO_TCP_PORT */
static int tcp_listen_open(void)
{
	// Create server socket - choose IPv6 or IPv4 based on config
#if defined(CONFIG_DASHIO_IPV6)
	server_socket_fd = zsock_socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
	if (server_socket_fd < 0) {
		LOG_ERR("Failed to create IPv6 server socket: %d", errno);
		return -errno;
	}

	// Allow IPv4 connections on IPv6 socket (dual-stack)
	int opt = 0;
	if (zsock_setsockopt(server_socket_fd, IPPROTO_IPV6, IPV6_V6ONLY, &opt, sizeof(opt)) < 0) {
		LOG_ERR("Failed to set IPV6_V6ONLY: %d", errno);
		// Continue anyway, this is not critical
	}

	// Set socket options
	int reuse_opt = 1;
	if (zsock_setsockopt(server_socket_fd, SOL_SOCKET, SO_REUSEADDR, &reuse_opt,
			     sizeof(reuse_opt)) < 0) {
		LOG_ERR("Failed to set SO_REUSEADDR: %d", errno);
		int err = -errno;

		zsock_close(server_socket_fd);
		server_socket_fd = -1;
		return err;
	}

	// Bind to configured port
	struct sockaddr_in6 server_addr = {0};
	server_addr.sin6_family = AF_INET6;
	server_addr.sin6_addr = in6addr_any;
	server_addr.sin6_port = htons(CONFIG_DASHIO_TCP_PORT);

	if (zsock_bind(server_socket_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) <
	    0) {
		LOG_ERR("Failed to bind IPv6 server socket to port %d: %d", CONFIG_DASHIO_TCP_PORT,
			errno);
		int err = -errno;

		zsock_close(server_socket_fd);
		server_socket_fd = -1;
		return err;
	}

	LOG_INF("IPv6 TCP server listening on port %d (dual-stack)", CONFIG_DASHIO_TCP_PORT);
#else
	server_socket_fd = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (server_socket_fd < 0) {
		LOG_ERR("Failed to create IPv4 server socket: %d", errno);
		return -errno;
	}

	// Set socket options
	int reuse_opt = 1;
	if (zsock_setsockopt(server_socket_fd, SOL_SOCKET, SO_REUSEADDR, &reuse_opt,
			     sizeof(reuse_opt)) < 0) {
		LOG_ERR("Failed to set SO_REUSEADDR: %d", errno);
		int err = -errno;

		zsock_close(server_socket_fd);
		server_socket_fd = -1;
		return err;
	}

	// Bind to configured port
	struct sockaddr_in server_addr = {0};
	server_addr.sin_family = AF_INET;
	server_addr.sin_addr.s_addr = INADDR_ANY;
	server_addr.sin_port = htons(CONFIG_DASHIO_TCP_PORT);

	if (zsock_bind(server_socket_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) <
	    0) {
		LOG_ERR("Failed to bind IPv4 server socket to port %d: %d", CONFIG_DASHIO_TCP_PORT,
			errno);
		int err = -errno;

		zsock_close(server_socket_fd);
		server_socket_fd = -1;
		return err;
	}

	LOG_INF("IPv4 TCP server listening on port %d", CONFIG_DASHIO_TCP_PORT);
#endif

	// Start listening
	if (zsock_listen(server_socket_fd, CONFIG_DASHIO_TCP_MAX_CLIENTS) < 0) {
		LOG_ERR("Failed to listen on server socket: %d", errno);
		int err = -errno;

		zsock_close(server_socket_fd);
		server_socket_fd = -1;
		return err;
	}
	return 0;
}

/* Close the listening socket and every client: TCP turned off */
static void tcp_close_all(void)
{
	for (size_t i = 0; i < ARRAY_SIZE(tcp_clients); i++) {
		if (tcp_clients[i].active) {
			remove_client(tcp_clients[i].socket_fd);
		}
	}
	if (server_socket_fd >= 0) {
		zsock_close(server_socket_fd);
		server_socket_fd = -1;
		LOG_INF("TCP server stopped");
	}
}

int tcp_set_enabled(bool enable)
{
	tcp_wanted = enable;
	if (enable) {
		k_event_post(&tcp_state, TCP_ENABLED);
	} else {
		k_event_clear(&tcp_state, TCP_ENABLED);
	}
	return 0;
}

int tcp_num_clients(void)
{
	int count = 0;

	for (size_t i = 0; i < ARRAY_SIZE(tcp_clients); i++) {
		count += tcp_clients[i].active ? 1 : 0;
	}
	return count;
}

void tcp_accept_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

#if defined(CONFIG_DASHIO_IPV6)
	struct sockaddr_in6 client_addr;
	socklen_t client_addr_len = sizeof(client_addr);
#else
	struct sockaddr_in client_addr;
	socklen_t client_addr_len = sizeof(client_addr);
#endif

	LOG_INF("TCP accept thread started");

	while (1) {
		k_event_wait_all(&tcp_state, TCP_RUN, false, K_FOREVER);
		if (server_socket_fd < 0 && tcp_listen_open() < 0) {
			k_sleep(K_SECONDS(5));
			continue;
		}
		/* Wake each second, to notice TCP being turned off or the network going */
		struct zsock_pollfd listen_fd = {.fd = server_socket_fd, .events = ZSOCK_POLLIN};
		int ret = zsock_poll(&listen_fd, 1, MSEC_PER_SEC);

		if (k_event_test(&tcp_state, TCP_RUN) != TCP_RUN) {
			tcp_close_all();
			continue;
		}
		if (ret <= 0) {
			continue;
		}
		client_addr_len = sizeof(client_addr);
		int client_fd =
			zsock_accept(server_socket_fd, (struct sockaddr *)&client_addr, &client_addr_len);

		if (client_fd < 0) {
			LOG_ERR("Accept failed: %d", errno);
			k_msleep(1000);
			continue;
		}

		/*
		 * Keepalive: a client that vanished without closing (out of range, the app killed)
		 * would otherwise hold its slot for good. Probed after CONFIG_DASHIO_TCP_KEEPALIVE_S
		 * of silence, 3 times 10 s apart, then the read fails and the client is removed.
		 */
		static const struct {
			int level;
			int option;
			int value;
		} keepalive[] = {
			{SOL_SOCKET, SO_KEEPALIVE, 1},
			{IPPROTO_TCP, ZSOCK_TCP_KEEPIDLE, CONFIG_DASHIO_TCP_KEEPALIVE_S},
			{IPPROTO_TCP, ZSOCK_TCP_KEEPINTVL, 10},
			{IPPROTO_TCP, ZSOCK_TCP_KEEPCNT, 3},
		};

		for (size_t i = 0; i < ARRAY_SIZE(keepalive); i++) {
			if (zsock_setsockopt(client_fd, keepalive[i].level, keepalive[i].option,
					     &keepalive[i].value, sizeof(keepalive[i].value)) < 0) {
				LOG_WRN("TCP keepalive option %d: %d", keepalive[i].option, errno);
			}
		}

#if defined(CONFIG_DASHIO_IPV6)
		char addr_str[INET6_ADDRSTRLEN];
		if (client_addr.sin6_family == AF_INET6) {
			zsock_inet_ntop(AF_INET6, &client_addr.sin6_addr, addr_str, sizeof(addr_str));
			LOG_INF("New TCP client connected from [%s]:%d", addr_str,
				ntohs(client_addr.sin6_port));
		} else {
			// IPv4-mapped IPv6 address
			struct sockaddr_in *ipv4_addr = (struct sockaddr_in *)&client_addr;
			zsock_inet_ntop(AF_INET, &ipv4_addr->sin_addr, addr_str, sizeof(addr_str));
			LOG_INF("New TCP client connected from %s:%d", addr_str,
				ntohs(ipv4_addr->sin_port));
		}
#else
		char addr_str[INET_ADDRSTRLEN];
		zsock_inet_ntop(AF_INET, &client_addr.sin_addr, addr_str, sizeof(addr_str));
		LOG_INF("New TCP client connected from %s:%d", addr_str, ntohs(client_addr.sin_port));
#endif

		// Convert to sockaddr_in for compatibility with existing add_client function
		struct sockaddr_in client_addr_compat;
#if defined(CONFIG_DASHIO_IPV6)
		if (client_addr.sin6_family == AF_INET6) {
			// For IPv6, we'll store family info but convert for compatibility
			client_addr_compat.sin_family = AF_INET6; // Mark as IPv6
			client_addr_compat.sin_port = client_addr.sin6_port;
			// Note: This is a simplified conversion - in production you might want
			// to handle IPv6 addresses more completely
		} else {
			memcpy(&client_addr_compat, &client_addr, sizeof(struct sockaddr_in));
		}
#else
		client_addr_compat = client_addr;
#endif

		struct tcp_client *client = add_client(client_fd, &client_addr_compat);
		if (!client) {
			LOG_ERR("Failed to add client, closing connection");
			zsock_close(client_fd);
		}
	}
}

/* TCP receive thread - handles incoming data from all clients and outbound zbus messages */
void tcp_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	static char rx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
	struct zsock_pollfd poll_fds[CONFIG_DASHIO_TCP_MAX_CLIENTS];

	LOG_INF("TCP socket thread started");

	/* Main loop - handle incoming client data */
	while (1) {
		// Setup poll array for client sockets
		int nfds = 0;
		k_mutex_lock(&clients_mutex, K_FOREVER);
		struct tcp_client *client;
		SYS_SLIST_FOR_EACH_CONTAINER(&active_clients, client, node) {
			if (client->active && nfds < CONFIG_DASHIO_TCP_MAX_CLIENTS) {
				poll_fds[nfds].fd = client->socket_fd;
				poll_fds[nfds].events = ZSOCK_POLLIN;
				poll_fds[nfds].revents = 0;
				nfds++;
			}
		}
		k_mutex_unlock(&clients_mutex);

		if (nfds == 0) {
			k_sem_take(&client_added, K_FOREVER); // Until a client connects
			continue;
		}
		/* Short, so a client that connects meanwhile is soon polled too */
		int ret = zsock_poll(poll_fds, nfds, 200);

		if (ret > 0) {
			// Process socket events
			for (int i = 0; i < nfds; i++) {
				if (poll_fds[i].revents & ZSOCK_POLLIN) {
					// Receive data from client
					int bytes_received = zsock_recv(poll_fds[i].fd, rx_buffer,
								  sizeof(rx_buffer) - 1, 0);

					if (bytes_received > 0) {
						dashio_led_traffic(DASHIO_LED_TCP);
						// Process received data and forward to DCM
						int processed = tcp_rx_msg(
							poll_fds[i].fd, rx_buffer, bytes_received);
						if (processed < 0) {
							LOG_ERR("Error processing message from "
								"socket %d: %d",
								poll_fds[i].fd, processed);
						}
					} else if (bytes_received == 0) {
						// Client disconnected gracefully
						LOG_INF("Client disconnected (socket %d)",
							poll_fds[i].fd);
						remove_client(poll_fds[i].fd);
						continue; // Its socket number may be reused at once
					} else {
						// Receive error
						if (errno != EAGAIN && errno != EWOULDBLOCK) {
							LOG_ERR("Recv error on socket %d: %d",
								poll_fds[i].fd, errno);
							remove_client(poll_fds[i].fd);
							continue;
						}
					}
				}

				// Check for socket errors
				if (poll_fds[i].revents &
				    (ZSOCK_POLLHUP | ZSOCK_POLLERR | ZSOCK_POLLNVAL)) {
					LOG_INF("Socket closed (socket %d)", poll_fds[i].fd);
					remove_client(poll_fds[i].fd);
				}
			}
		} else if (ret < 0) {
			LOG_ERR("Poll error: %d", errno);
			k_msleep(1000); // Delay on error
		}
		// ret == 0 is timeout, which is normal - just continue
	}
}

/* TCP tx thread - sends the outbound messages */
void tcp_zbus_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	LOG_INF("TCP tx thread started");
	dashio_tx_queue_start(&tcp_tx_queue);
	while (1) {
		struct net_buf *buf = dashio_tx_queue_get(&tcp_tx_queue, K_FOREVER);

		if (buf != NULL) {
			tcp_send_tx_buf(buf);
			net_buf_unref(buf);
		}
	}
}

void tcp_task_cleanup(void)
{
	// Abort threads
	if (tcp_zbus_tid) {
		k_thread_abort(tcp_zbus_tid);
		tcp_zbus_tid = 0;
	}

	if (tcp_accept_tid) {
		k_thread_abort(tcp_accept_tid);
		tcp_accept_tid = 0;
	}

	if (tcp_task_tid) {
		k_thread_abort(tcp_task_tid);
		tcp_task_tid = 0;
	}

	// Existing cleanup code...
	k_mutex_lock(&clients_mutex, K_FOREVER);

	// Clean up all clients
	struct tcp_client *client;
	SYS_SLIST_FOR_EACH_CONTAINER(&active_clients, client, node) {
		if (client->active) {
			dashio_rx_message_free(&client->parser);
			zsock_close(client->socket_fd);
			client->active = false;
		}
	}
	sys_slist_init(&active_clients);

	k_mutex_unlock(&clients_mutex);

	if (server_socket_fd >= 0) {
		zsock_close(server_socket_fd);
		server_socket_fd = -1;
	}
}

/*
 * Listen only while the network is up (conn_mgr's L4 events, dashio_network.c): with no interface
 * the bind fails (EADDRNOTAVAIL), and a network that comes up late is picked up the same way.
 */
static void tcp_network_event(const struct dashio_app_event_msg *evt)
{
	if (evt->event == DASHIO_APP_EVT_NETWORK_UP) {
		k_event_post(&tcp_state, TCP_NET_UP);
	} else if (evt->event == DASHIO_APP_EVT_NETWORK_DOWN) {
		k_event_clear(&tcp_state, TCP_NET_UP);
	}
}

DASHIO_EVENT_HANDLER_DEFINE(tcp_network, 5, tcp_network_event);

bool tcp_conn_init(void)
{

	// Initialize mutex
	k_mutex_init(&clients_mutex);

	// Initialize client array
	for (int i = 0; i < CONFIG_DASHIO_TCP_MAX_CLIENTS; i++) {
		tcp_clients[i].active = false;
		tcp_clients[i].socket_fd = -1;
	}

	if (tcp_wanted) {
		k_event_post(&tcp_state, TCP_ENABLED); // The accept thread opens the listening socket
	}
	if (dashio_net_is_up()) {
		k_event_post(&tcp_state, TCP_NET_UP); // Up before the handler was listening
	}

	// Create accept thread
	tcp_accept_tid =
		k_thread_create(&tcp_accept_thread_data, tcp_accept_stack_area,
				K_THREAD_STACK_SIZEOF(tcp_accept_stack_area),
				tcp_accept_thread_function, NULL, NULL, NULL,
				TCP_CONN_PRIORITY - 1, // Higher priority for accepting connections
				0, K_NO_WAIT);
#if IS_ENABLED(CONFIG_THREAD_NAME)
	k_thread_name_set(tcp_accept_tid, "DashIO TCP Accept");
#endif
	// Create main TCP thread
	tcp_task_tid =
		k_thread_create(&tcp_task_thread_data, tcp_task_stack_area,
				K_THREAD_STACK_SIZEOF(tcp_task_stack_area), tcp_thread_function,
				NULL, NULL, NULL, TCP_CONN_PRIORITY, 0, K_NO_WAIT);
#if IS_ENABLED(CONFIG_THREAD_NAME)
	k_thread_name_set(tcp_task_tid, "DashIO TCP Conn");
#endif
	// Create ZBus subscriber thread
	tcp_zbus_tid =
		k_thread_create(&tcp_zbus_thread_data, tcp_zbus_stack_area,
				K_THREAD_STACK_SIZEOF(tcp_zbus_stack_area),
				tcp_zbus_thread_function, NULL, NULL, NULL,
				TCP_CONN_PRIORITY - 1, // Higher priority for outbound messages
				0, K_NO_WAIT);
#if IS_ENABLED(CONFIG_THREAD_NAME)
	k_thread_name_set(tcp_zbus_tid, "DashIO TCP ZBus");
#endif
	LOG_INF("TCP connection init successful");
	return true;
}
