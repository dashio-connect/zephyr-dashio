/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * The TCP connection: a server on CONFIG_DASHIO_TCP_PORT that Dash apps on the same network
 * connect to, found by mDNS (_DashIO._tcp). Three threads: one accepts clients, one reads from
 * them, one sends the outbound messages.
 */

#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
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

#define TCP_SEND_TRIES 5 // While the socket's buffers are full

struct tcp_client {
	sys_snode_t node;
	int socket_fd;
	dashio_rx_message_t parser; // Each client's messages are parsed apart
	bool active;
};

static struct tcp_client tcp_clients[CONFIG_DASHIO_TCP_MAX_CLIENTS];
static sys_slist_t active_clients = SYS_SLIST_STATIC_INIT(&active_clients);
static K_MUTEX_DEFINE(clients_mutex);
static K_SEM_DEFINE(client_added, 0, 1); // Wakes the receive thread for a new client
static int server_socket_fd = -1;

#define TCP_ENABLED BIT(0)
#define TCP_NET_UP  BIT(1) /* An interface has an address: nothing to bind to without one */
#define TCP_RUN     (TCP_ENABLED | TCP_NET_UP)

static bool tcp_wanted = true;    // tcp_set_enabled(), which may come before tcp_conn_init()
static K_EVENT_DEFINE(tcp_state); // dashio_tcp_enable()

DNS_SD_REGISTER_TCP_SERVICE(dashio_service, CONFIG_NET_HOSTNAME, "_DashIO", "local",
			    DNS_SD_EMPTY_TXT, CONFIG_DASHIO_TCP_PORT);

K_THREAD_STACK_DEFINE(tcp_task_stack_area, CONFIG_DASHIO_TCP_RX_STACK_SIZE);
K_THREAD_STACK_DEFINE(tcp_accept_stack_area, CONFIG_DASHIO_TCP_CONNECT_STACK_SIZE);
K_THREAD_STACK_DEFINE(tcp_zbus_stack_area, CONFIG_DASHIO_TCP_TX_STACK_SIZE);

static struct k_thread tcp_zbus_thread_data;
static struct k_thread tcp_task_thread_data;
static struct k_thread tcp_accept_thread_data;

DASHIO_TX_QUEUE_DEFINE(tcp_tx_queue, DASHIO_TCP_CONN_BIT);

/* Call with clients_mutex held */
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

static struct tcp_client *add_client(int socket_fd)
{
	struct tcp_client *client = NULL;

	k_mutex_lock(&clients_mutex, K_FOREVER);
	for (size_t i = 0; i < ARRAY_SIZE(tcp_clients); i++) {
		if (!tcp_clients[i].active) {
			client = &tcp_clients[i];
			break;
		}
	}
	if (client != NULL) {
		client->socket_fd = socket_fd;
		client->active = true;
		dashio_rx_message_init(&client->parser);
		dashio_conn_tcp_init(&client->parser.dashio_connection, socket_fd);
		sys_slist_append(&active_clients, &client->node);
		k_sem_give(&client_added);
	}
	k_mutex_unlock(&clients_mutex);

	if (client == NULL) {
		LOG_WRN("No available client slots");
		return NULL;
	}
	dashio_led_connected(DASHIO_LED_TCP);
	dashio_app_event(DASHIO_APP_EVT_TCP_CONNECTED, &client->parser.dashio_connection, 0);
	LOG_INF("Added TCP client (socket %d)", socket_fd);
	return client;
}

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
		dashio_app_event(DASHIO_APP_EVT_TCP_DISCONNECTED, &client->parser.dashio_connection,
				 0);
		LOG_INF("Removed TCP client (socket %d)", socket_fd);
	}
	k_mutex_unlock(&clients_mutex);
}

/* Received data, for the client's parser */
static int tcp_rx_msg(int socket_fd, const char *data, size_t len)
{
	struct tcp_client *client = find_client_by_socket(socket_fd);

	if (!client) {
		LOG_WRN("Unknown client socket %d", socket_fd);
		return -ENOENT;
	}
	return dashio_rx_feed(&client->parser, data, len);
}

/* A send failed because the client has gone: expected, as clients come and go */
static bool client_gone(int err)
{
	return err == -ENOTCONN || err == -EBADF || err == -EPIPE || err == -ECONNRESET;
}

/* Send a message whole to one client, trying again a few times while its buffers are full */
static int tcp_send(int socket_fd, const char *data, size_t len)
{
	int tries = 0;

	while (len > 0) {
		ssize_t sent = zsock_send(socket_fd, data, len, 0);

		if (sent >= 0) {
			data += sent;
			len -= sent;
			continue;
		}
		int err = -errno;

		if ((err != -EAGAIN && err != -EWOULDBLOCK) || ++tries == TCP_SEND_TRIES) {
			if (!client_gone(err)) {
				LOG_ERR("Failed to send to socket %d: %d", socket_fd, err);
			}
			return err;
		}
		LOG_WRN("TCP buffers full, retry %d/%d", tries, TCP_SEND_TRIES - 1);
		k_msleep(100 * tries);
	}
	return 0;
}

/* Send an outbound message: to the client it's for, or to every client */
static void tcp_send_tx_buf(struct net_buf *buf)
{
	const struct dashio_tx_meta *meta = dashio_tx_meta(buf);

	dashio_led_traffic(DASHIO_LED_TCP);
	if (meta->to.connection != DASHIO_ALL_CONN) {
		(void)tcp_send(meta->to.connection_id.tcp_socket_fd, (const char *)buf->data,
			       buf->len);
		return;
	}
	k_mutex_lock(&clients_mutex, K_FOREVER);

	struct tcp_client *client;

	SYS_SLIST_FOR_EACH_CONTAINER(&active_clients, client, node) {
		(void)tcp_send(client->socket_fd, (const char *)buf->data, buf->len);
	}
	k_mutex_unlock(&clients_mutex);
}

/* Close a socket that failed to set up, logging why; returns the error */
static int listen_failed(const char *what)
{
	int err = -errno;

	LOG_ERR("TCP server: %s failed: %d", what, err);
	zsock_close(server_socket_fd);
	server_socket_fd = -1;
	return err;
}

/* Open the listening socket on CONFIG_DASHIO_TCP_PORT: IPv6 and IPv4 (dual-stack), or IPv4 */
static int tcp_listen_open(void)
{
	int reuse = 1;
#if defined(CONFIG_DASHIO_IPV6)
	struct sockaddr_in6 addr = {.sin6_family = AF_INET6,
				    .sin6_addr = in6addr_any,
				    .sin6_port = htons(CONFIG_DASHIO_TCP_PORT)};
	int v6only = 0;
#else
	struct sockaddr_in addr = {.sin_family = AF_INET,
				   .sin_addr.s_addr = INADDR_ANY,
				   .sin_port = htons(CONFIG_DASHIO_TCP_PORT)};
#endif

	server_socket_fd =
		zsock_socket(((struct sockaddr *)&addr)->sa_family, SOCK_STREAM, IPPROTO_TCP);
	if (server_socket_fd < 0) {
		LOG_ERR("Failed to create the TCP server socket: %d", errno);
		return -errno;
	}
#if defined(CONFIG_DASHIO_IPV6)
	/* IPv4 connections too; not critical */
	if (zsock_setsockopt(server_socket_fd, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only)) <
	    0) {
		LOG_ERR("Failed to set IPV6_V6ONLY: %d", errno);
	}
#endif
	if (zsock_setsockopt(server_socket_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) <
	    0) {
		return listen_failed("SO_REUSEADDR");
	}
	if (zsock_bind(server_socket_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		return listen_failed("bind");
	}
	if (zsock_listen(server_socket_fd, CONFIG_DASHIO_TCP_MAX_CLIENTS) < 0) {
		return listen_failed("listen");
	}
	LOG_INF("TCP server listening on port %d", CONFIG_DASHIO_TCP_PORT);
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

/*
 * Keepalive: a client that vanished without closing (out of range, the app killed) would
 * otherwise hold its slot for good. Probed after CONFIG_DASHIO_TCP_KEEPALIVE_S of silence, 3 times
 * 10 s apart, then the read fails and the client is removed.
 */
static void set_keepalive(int client_fd)
{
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
}

/* Log where a client connected from */
static void log_client(const struct sockaddr_storage *addr)
{
	char addr_str[NET_IPV6_ADDR_LEN];
	const void *ip;
	uint16_t port;

	if (addr->ss_family == AF_INET6) {
		ip = &((const struct sockaddr_in6 *)addr)->sin6_addr;
		port = ((const struct sockaddr_in6 *)addr)->sin6_port;
	} else {
		ip = &((const struct sockaddr_in *)addr)->sin_addr;
		port = ((const struct sockaddr_in *)addr)->sin_port;
	}
	zsock_inet_ntop(addr->ss_family, ip, addr_str, sizeof(addr_str));
	LOG_INF("New TCP client connected from %s port %d", addr_str, ntohs(port));
}

/* The accept thread: listens while TCP is enabled and the network up, and takes new clients */
static void tcp_accept_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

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

		struct sockaddr_storage client_addr;
		socklen_t client_addr_len = sizeof(client_addr);
		int client_fd = zsock_accept(server_socket_fd, (struct sockaddr *)&client_addr,
					     &client_addr_len);

		if (client_fd < 0) {
			LOG_ERR("Accept failed: %d", errno);
			k_msleep(1000);
			continue;
		}
		set_keepalive(client_fd);
		log_client(&client_addr);
		if (add_client(client_fd) == NULL) {
			LOG_ERR("Failed to add client, closing connection");
			zsock_close(client_fd);
		}
	}
}

/*
 * Read from a client that poll() says has data or has gone. False if the client was removed:
 * its socket number may be reused at once.
 */
static bool tcp_read_client(const struct zsock_pollfd *pfd)
{
	static char rx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];

	if (pfd->revents & ZSOCK_POLLIN) {
		ssize_t received = zsock_recv(pfd->fd, rx_buffer, sizeof(rx_buffer), 0);

		if (received > 0) {
			dashio_led_traffic(DASHIO_LED_TCP);
			int err = tcp_rx_msg(pfd->fd, rx_buffer, received);

			if (err < 0) {
				LOG_ERR("Error processing message from socket %d: %d", pfd->fd,
					err);
			}
		} else if (received == 0) {
			LOG_INF("Client disconnected (socket %d)", pfd->fd);
			remove_client(pfd->fd);
			return false;
		} else if (errno != EAGAIN && errno != EWOULDBLOCK) {
			LOG_ERR("Recv error on socket %d: %d", pfd->fd, errno);
			remove_client(pfd->fd);
			return false;
		}
	}
	if (pfd->revents & (ZSOCK_POLLHUP | ZSOCK_POLLERR | ZSOCK_POLLNVAL)) {
		LOG_INF("Socket closed (socket %d)", pfd->fd);
		remove_client(pfd->fd);
		return false;
	}
	return true;
}

/* The receive thread: reads what every client sends */
static void tcp_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	struct zsock_pollfd poll_fds[CONFIG_DASHIO_TCP_MAX_CLIENTS];

	LOG_INF("TCP socket thread started");
	while (1) {
		int nfds = 0;
		struct tcp_client *client;

		k_mutex_lock(&clients_mutex, K_FOREVER);
		SYS_SLIST_FOR_EACH_CONTAINER(&active_clients, client, node) {
			poll_fds[nfds++] = (struct zsock_pollfd){.fd = client->socket_fd,
								 .events = ZSOCK_POLLIN};
		}
		k_mutex_unlock(&clients_mutex);

		if (nfds == 0) {
			k_sem_take(&client_added, K_FOREVER); // Until a client connects
			continue;
		}
		/* Short, so a client that connects meanwhile is soon polled too */
		int ret = zsock_poll(poll_fds, nfds, 200);

		if (ret < 0) {
			LOG_ERR("Poll error: %d", errno);
			k_msleep(1000);
			continue;
		}
		for (int i = 0; ret > 0 && i < nfds; i++) {
			(void)tcp_read_client(&poll_fds[i]);
		}
	}
}

/* The tx thread: sends the outbound messages */
static void tcp_zbus_thread_function(void *p1, void *p2, void *p3)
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
	if (tcp_wanted) {
		k_event_post(&tcp_state,
			     TCP_ENABLED); // The accept thread opens the listening socket
	}
	if (dashio_net_is_up()) {
		k_event_post(&tcp_state, TCP_NET_UP); // Up before the handler was listening
	}

	(void)k_thread_create(&tcp_accept_thread_data, tcp_accept_stack_area,
			      K_THREAD_STACK_SIZEOF(tcp_accept_stack_area),
			      tcp_accept_thread_function, NULL, NULL, NULL,
			      TCP_CONN_PRIORITY - 1, // Higher priority for accepting connections
			      0, K_NO_WAIT);
	(void)k_thread_name_set(&tcp_accept_thread_data, "DashIO TCP Accept");
	(void)k_thread_create(&tcp_task_thread_data, tcp_task_stack_area,
			      K_THREAD_STACK_SIZEOF(tcp_task_stack_area), tcp_thread_function, NULL,
			      NULL, NULL, TCP_CONN_PRIORITY, 0, K_NO_WAIT);
	(void)k_thread_name_set(&tcp_task_thread_data, "DashIO TCP Conn");
	(void)k_thread_create(&tcp_zbus_thread_data, tcp_zbus_stack_area,
			      K_THREAD_STACK_SIZEOF(tcp_zbus_stack_area), tcp_zbus_thread_function,
			      NULL, NULL, NULL,
			      TCP_CONN_PRIORITY - 1, // Higher priority for outbound messages
			      0, K_NO_WAIT);
	(void)k_thread_name_set(&tcp_zbus_thread_data, "DashIO TCP ZBus");
	LOG_INF("TCP connection init successful");
	return true;
}
