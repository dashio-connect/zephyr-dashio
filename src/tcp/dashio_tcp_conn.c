#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
#include <stdio.h>
#include <dashio_tcp_conn.h>
#include <dashio_internals.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/slist.h>
#include <zephyr/net/mdns_responder.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/net_event.h>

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
static int server_socket_fd = -1;

K_THREAD_STACK_DEFINE(tcp_task_stack_area, TCP_CONN_STACK_SIZE);
K_THREAD_STACK_DEFINE(tcp_accept_stack_area, 2048);
K_THREAD_STACK_DEFINE(tcp_zbus_stack_area, 2048);

struct k_thread tcp_zbus_thread_data;
struct k_thread tcp_task_thread_data;
struct k_thread tcp_accept_thread_data;

ZBUS_SUBSCRIBER_DEFINE(tcp_outbound_sub, 4);

void tcp_thread_function(void *p1, void *p2, void *p3);
void tcp_accept_thread_function(void *p1, void *p2, void *p3);

static k_tid_t tcp_task_tid = 0;
static k_tid_t tcp_accept_tid = 0;
static k_tid_t tcp_zbus_tid = 0;

static uint16_t max_message_length = CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH;

// Find client by socket fd
static struct tcp_client* find_client_by_socket(int socket_fd) {
    struct tcp_client *client;
    SYS_SLIST_FOR_EACH_CONTAINER(&active_clients, client, node) {
        if (client->socket_fd == socket_fd) {
            return client;
        }
    }
    return NULL;
}

// Add new client
static struct tcp_client* add_client(int socket_fd, struct sockaddr_in *addr) {
    k_mutex_lock(&clients_mutex, K_FOREVER);

    // Find available slot
    for (int i = 0; i < CONFIG_DASHIO_TCP_PORT; i++) {
        if (!tcp_clients[i].active) {
            tcp_clients[i].socket_fd = socket_fd;
            tcp_clients[i].active = true;
            tcp_clients[i].addr = *addr;

            // Initialize parser for this client
            int ret = dashio_rx_message_init(&tcp_clients[i].parser);
            if (ret < 0) {
                printk("Failed to initialize parser for client %d: %d\n", i, ret);
                tcp_clients[i].active = false;
                k_mutex_unlock(&clients_mutex);
                return NULL;
            }

            dashio_conn_tcp_init(&tcp_clients[i].parser.dashio_connection, socket_fd);
            sys_slist_append(&active_clients, &tcp_clients[i].node);

            k_mutex_unlock(&clients_mutex);
            printk("Added TCP client %d (socket %d)\n", i, socket_fd);
            return &tcp_clients[i];
        }
    }

    k_mutex_unlock(&clients_mutex);
    printk("No available client slots\n");
    return NULL;
}

// Remove client
static void remove_client(int socket_fd) {
    k_mutex_lock(&clients_mutex, K_FOREVER);

    struct tcp_client *client = find_client_by_socket(socket_fd);
    if (client) {
        sys_slist_remove(&active_clients, NULL, &client->node);
        dashio_rx_message_free(&client->parser);
        close(client->socket_fd);
        client->active = false;
        printk("Removed TCP client (socket %d)\n", socket_fd);
    }

    k_mutex_unlock(&clients_mutex);
}

// Process received data for a specific client
int tcp_rx_msg(int tcp_socket_fd, const char* tcp_message, uint16_t tcp_message_len) {
    struct tcp_client *client = find_client_by_socket(tcp_socket_fd);
    if (!client) {
        printk("Unknown client socket %d\n", tcp_socket_fd);
        return -ENOENT;
    }

    int err;
    const char *remaining = tcp_message;
    size_t remaining_len = tcp_message_len;
    int messages_processed = 0;

    while (remaining_len > 0) {
        // Process fragment, get pointer to remaining data
        const char *next = dashio_message_append_fragment(&client->parser, remaining, remaining_len);

        if (client->parser.error_state != 0) {
            // Error occurred
            return -client->parser.error_state;
        }

        if (next != NULL) {
            // Message completed
            messages_processed++;

            // Get the completed message structure
            const dashio_rx_msg_t* completed_msg = dashio_get_completed_rx_msg(&client->parser);

            if (completed_msg && completed_msg->control_type != DASHIO_CONTROL_INVALID) {
                // Send the structured message to DCM
                err = send_rx_msg_to_dcm(completed_msg);
                if (err) {
                    printk("Failed to send message to DCM: %d\n", err);
                }
            }

            // Calculate how many bytes were consumed
            size_t consumed = next - remaining;

            // Reset for next message
            dashio_rx_message_reset(&client->parser);
            dashio_conn_tcp_init(&client->parser.dashio_connection, tcp_socket_fd);

            // Continue with remaining fragment
            remaining = next;
            remaining_len -= consumed;
        } else {
            // Fragment completely processed, but message incomplete
            // Wait for more data
            break;
        }
    }
    return messages_processed;
}

int tcp_send_message_chunk(int tcp_socket_fd, const char *chunk, uint16_t chunk_len) {
    int err;
    int retry_count = 0;
    const int max_retries = 5;

    do {
        err = send(tcp_socket_fd, chunk, chunk_len, 0);

        if (err < 0) {
            err = -errno;
            if (err == -EAGAIN || err == -EWOULDBLOCK) {
                retry_count++;
                if (retry_count < max_retries) {
                    printk("TCP buffers full, retry %d/%d\n", retry_count, max_retries);
                    k_msleep(100 * retry_count);
                } else {
                    printk("Failed to send chunk after %d retries\n", max_retries);
                    return err;
                }
            } else {
                printk("Failed to send TCP, err: %d\n", err);
                return err;
            }
        } else if (err != chunk_len) {
            printk("Partial send: %d/%d bytes\n", err, chunk_len);
            return -EIO;
        }
    } while (err < 0 && (err == -EAGAIN || err == -EWOULDBLOCK) && retry_count < max_retries);

    return 0;
}

int tcp_send_chunky_message(int tcp_socket_fd, const char* message, uint16_t message_length) {
    if (message == NULL || message_length == 0) {
        return -EINVAL;
    }
    int ret;

    if (message_length <= max_message_length) {
        // Single message
        ret = tcp_send_message_chunk(tcp_socket_fd, message, message_length);
        if (ret != 0) {
            printk("Failed to send TCP err: %d\n", ret);
            return ret;
        }
        printk("--> TCP Sent Length: %d bytes to socket %d\n", message_length, tcp_socket_fd);
        return 0;
    } else {
        // Multiple chunks - send directly from original buffer
        int start = 0;
        int chunk_num = 0;

        while (start < message_length) {
            int chunk_size = (message_length - start > max_message_length) ?
                           max_message_length : (message_length - start);

            ret = tcp_send_message_chunk(tcp_socket_fd, message + start, chunk_size);
            if (ret != 0) {
                printk("Failed to send TCP chunk num: %d, err: %d\n", chunk_num, ret);
                return ret;
            }

            start += chunk_size;
            chunk_num++;
        }
    }
    printk("--> TCP Sent Length: %d bytes to socket %d\n", message_length, tcp_socket_fd);
    return 0;
}

static void tcp_send_to_all(const char* message, uint16_t message_length) {
    k_mutex_lock(&clients_mutex, K_FOREVER);

    struct tcp_client *client;
    SYS_SLIST_FOR_EACH_CONTAINER(&active_clients, client, node) {
        if (client->active) {
            int ret = tcp_send_chunky_message(client->socket_fd, message, message_length);
            if (ret != 0) {
                printk("Failed to send to client socket %d: %d\n", client->socket_fd, ret);
                // Could mark client for removal here if send fails
            }
        }
    }
    k_mutex_unlock(&clients_mutex);
}

/* TCP outbound message subscriber */
static void tcp_outbound_subscriber(const struct zbus_channel *chan)
{
    dashio_tx_message_t *tx_msg;
    int ret;

    /* Get the message from the channel */
    ret = zbus_chan_read(chan, &tx_msg, K_MSEC(100));
    if (ret != 0) {
        printk("zbus read failed: %d\n", ret);
        return;
    }

    /* Check if this message is for TCP connections using target_mask */
    uint32_t tcp_mask = (1 << DASHIO_TCP_CONN);
    if (!(tx_msg->target_mask & tcp_mask)) {
        return; /* Not for TCP */
    }

    if (tx_msg->dashio_to_connection.connection == DASHIO_ALL_CONN) {
        tcp_send_to_all(tx_msg->message, tx_msg->message_length);
    } else {
        /* Get the TCP connection handle */
        int tcp_socket_fd = tx_msg->dashio_to_connection.connection_id.tcp_socket_fd;
        /* Send the message via TCP */
        ret = tcp_send_chunky_message(tcp_socket_fd, tx_msg->message, tx_msg->message_length);
        if (ret != 0) {
            printk("Failed to send TCP message err: %d\n", ret);
        }
    }
    dashio_send_complete(DASHIO_TCP_CONN);
}

/* TCP accept thread - handles new client connections */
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

    printk("TCP accept thread started\n");

    while (1) {
        int client_fd = accept(server_socket_fd, (struct sockaddr*)&client_addr, &client_addr_len);

        if (client_fd < 0) {
            printk("Accept failed: %d\n", errno);
            k_msleep(1000);
            continue;
        }

        // Set socket options for better handling
        // Note: Non-blocking mode may not be necessary with proper polling
        int keepalive = 1;
        if (zsock_setsockopt(client_fd, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive)) < 0) {
            printk("Failed to set keepalive on client socket: %d\n", errno);
        }

#if defined(CONFIG_DASHIO_IPV6)
        char addr_str[INET6_ADDRSTRLEN];
        if (client_addr.sin6_family == AF_INET6) {
            inet_ntop(AF_INET6, &client_addr.sin6_addr, addr_str, sizeof(addr_str));
            printk("New TCP client connected from [%s]:%d\n",
                   addr_str, ntohs(client_addr.sin6_port));
        } else {
            // IPv4-mapped IPv6 address
            struct sockaddr_in *ipv4_addr = (struct sockaddr_in*)&client_addr;
            printk("New TCP client connected from %s:%d\n",
                   inet_ntoa(ipv4_addr->sin_addr),
                   ntohs(ipv4_addr->sin_port));
        }
#else
        printk("New TCP client connected from %s:%d\n",
               inet_ntoa(client_addr.sin_addr),
               ntohs(client_addr.sin_port));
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
            printk("Failed to add client, closing connection\n");
            close(client_fd);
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

    printk("TCP socket thread started\n");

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

        // Poll client sockets for incoming data
        int poll_timeout = (nfds > 0) ? 1000 : 5000; // 1s with clients, 5s without
        int ret = zsock_poll(poll_fds, nfds, poll_timeout);

        if (ret > 0) {
            // Process socket events
            for (int i = 0; i < nfds; i++) {
                if (poll_fds[i].revents & ZSOCK_POLLIN) {
                    // Receive data from client
                    int bytes_received = recv(poll_fds[i].fd, rx_buffer, sizeof(rx_buffer) - 1, 0);

                    if (bytes_received > 0) {
                        // Process received data and forward to DCM
                        int processed = tcp_rx_msg(poll_fds[i].fd, rx_buffer, bytes_received);
                        if (processed < 0) {
                            printk("Error processing message from socket %d: %d\n",
                                   poll_fds[i].fd, processed);
                        } else if (processed > 0) {
                            printk("Processed %d messages from socket %d\n", processed, poll_fds[i].fd);
                        }
                    } else if (bytes_received == 0) {
                        // Client disconnected gracefully
                        printk("Client disconnected (socket %d)\n", poll_fds[i].fd);
                        remove_client(poll_fds[i].fd);
                    } else {
                        // Receive error
                        if (errno != EAGAIN && errno != EWOULDBLOCK) {
                            printk("Recv error on socket %d: %d\n", poll_fds[i].fd, errno);
                            remove_client(poll_fds[i].fd);
                        }
                    }
                }

                // Check for socket errors
                if (poll_fds[i].revents & (ZSOCK_POLLHUP | ZSOCK_POLLERR)) {
                    printk("Socket error/hangup on socket %d\n", poll_fds[i].fd);
                    remove_client(poll_fds[i].fd);
                }
            }
        } else if (ret < 0) {
            printk("Poll error: %d\n", errno);
            k_msleep(1000); // Delay on error
        }
        // ret == 0 is timeout, which is normal - just continue
    }
}

/* Dedicated ZBus subscriber thread - handles ONLY outbound messages */
void tcp_zbus_thread_function(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    const struct zbus_channel *chan;
    int ret;

    printk("TCP ZBus thread started\n");

    /* Main loop - handle ONLY outbound zbus messages */
    while (1) {
        // Wait for outbound zbus messages (blocking, no timeout)
        ret = zbus_sub_wait(&tcp_outbound_sub, &chan, K_FOREVER);
        if (ret == 0) {
            printk("DEBUG: Processing zbus message in dedicated thread\n");
            tcp_outbound_subscriber(chan);
        } else {
            printk("zbus_sub_wait failed: %d\n", ret);
            // Small delay to prevent tight loop on persistent errors
            k_msleep(100);
        }
    }
}

void tcp_task_cleanup(void) {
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
            close(client->socket_fd);
            client->active = false;
        }
    }
    sys_slist_init(&active_clients);

    k_mutex_unlock(&clients_mutex);

    if (server_socket_fd >= 0) {
        close(server_socket_fd);
        server_socket_fd = -1;
    }
}

bool tcp_conn_init(void) {

    // Initialize mutex
    k_mutex_init(&clients_mutex);

    // Initialize client array
    for (int i = 0; i < CONFIG_DASHIO_TCP_MAX_CLIENTS; i++) {
        tcp_clients[i].active = false;
        tcp_clients[i].socket_fd = -1;
    }

    // Create server socket - choose IPv6 or IPv4 based on config
#if defined(CONFIG_DASHIO_IPV6)
    server_socket_fd = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
    if (server_socket_fd < 0) {
        printk("Failed to create IPv6 server socket: %d\n", errno);
        return false;
    }

    // Allow IPv4 connections on IPv6 socket (dual-stack)
    int opt = 0;
    if (setsockopt(server_socket_fd, IPPROTO_IPV6, IPV6_V6ONLY, &opt, sizeof(opt)) < 0) {
        printk("Failed to set IPV6_V6ONLY: %d\n", errno);
        // Continue anyway, this is not critical
    }

    // Set socket options
    int reuse_opt = 1;
    if (setsockopt(server_socket_fd, SOL_SOCKET, SO_REUSEADDR, &reuse_opt, sizeof(reuse_opt)) < 0) {
        printk("Failed to set SO_REUSEADDR: %d\n", errno);
        close(server_socket_fd);
        return false;
    }

    // Bind to configured port
    struct sockaddr_in6 server_addr = {0};
    server_addr.sin6_family = AF_INET6;
    server_addr.sin6_addr = in6addr_any;
    server_addr.sin6_port = htons(CONFIG_DASHIO_TCP_PORT);

    if (bind(server_socket_fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        printk("Failed to bind IPv6 server socket to port %d: %d\n", CONFIG_DASHIO_TCP_PORT, errno);
        close(server_socket_fd);
        return false;
    }

    DNS_SD_REGISTER_TCP_SERVICE(dashio_service, CONFIG_NET_HOSTNAME,
                           "_DashIO", "local", DNS_SD_EMPTY_TXT,
                           CONFIG_DASHIO_TCP_PORT);
    printk("IPv6 TCP server listening on port %d (dual-stack)\n", CONFIG_DASHIO_TCP_PORT);
#else
    server_socket_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server_socket_fd < 0) {
        printk("Failed to create IPv4 server socket: %d\n", errno);
        return false;
    }

    // Set socket options
    int reuse_opt = 1;
    if (setsockopt(server_socket_fd, SOL_SOCKET, SO_REUSEADDR, &reuse_opt, sizeof(reuse_opt)) < 0) {
        printk("Failed to set SO_REUSEADDR: %d\n", errno);
        close(server_socket_fd);
        return false;
    }

    // Bind to configured port
    struct sockaddr_in server_addr = {0};
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(CONFIG_DASHIO_TCP_PORT);

    if (bind(server_socket_fd, (struct sockaddr*)&server_addr, sizeof(server_addr)) < 0) {
        printk("Failed to bind IPv4 server socket to port %d: %d\n", CONFIG_DASHIO_TCP_PORT, errno);
        close(server_socket_fd);
        return false;
    }
    DNS_SD_REGISTER_TCP_SERVICE(dashio_service, CONFIG_NET_HOSTNAME,
                               "_DashIO", "local", DNS_SD_EMPTY_TXT,
                               CONFIG_DASHIO_TCP_PORT);

    printk("IPv4 TCP server listening on port %d\n", CONFIG_DASHIO_TCP_PORT);
#endif

    // Start listening
    if (listen(server_socket_fd, CONFIG_DASHIO_TCP_MAX_CLIENTS) < 0) {
        printk("Failed to listen on server socket: %d\n", errno);
        close(server_socket_fd);
        return false;
    }
    // Create accept thread
    tcp_accept_tid = k_thread_create(
        &tcp_accept_thread_data,
        tcp_accept_stack_area,
        K_THREAD_STACK_SIZEOF(tcp_accept_stack_area),
        tcp_accept_thread_function,
        NULL, NULL, NULL,
        TCP_CONN_PRIORITY - 1, // Higher priority for accepting connections
        0,
        K_NO_WAIT
    );
    k_thread_name_set(tcp_accept_tid, "DashIO TCP Accept");

    // Create main TCP thread
    tcp_task_tid = k_thread_create(
        &tcp_task_thread_data,
        tcp_task_stack_area,
        K_THREAD_STACK_SIZEOF(tcp_task_stack_area),
        tcp_thread_function,
        NULL, NULL, NULL,
        TCP_CONN_PRIORITY,
        0,
        K_NO_WAIT
    );
    k_thread_name_set(tcp_task_tid, "DashIO TCP Conn");

    // Create ZBus subscriber thread
    tcp_zbus_tid = k_thread_create(
        &tcp_zbus_thread_data,
        tcp_zbus_stack_area,
        K_THREAD_STACK_SIZEOF(tcp_zbus_stack_area),
        tcp_zbus_thread_function,
        NULL, NULL, NULL,
        TCP_CONN_PRIORITY - 1, // Higher priority for outbound messages
        0,
        K_NO_WAIT
    );
    k_thread_name_set(tcp_zbus_tid, "DashIO TCP ZBus");

    printk("TCP connection init successful\n");
    return true;
}
