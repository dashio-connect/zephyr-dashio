#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
#include <stdio.h>
#include <dashio_mqtt_conn.h>
#include <dashio_internals.h>
#include <zephyr/net/mqtt.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/random/random.h>
#include <string.h>
#include <errno.h>

#define DASHIO_SERVER_URL "dash.dashio.io"
#define DASHIO_SERVER_PORT 8883
#define MQTT_CLIENT_ID_MAX_LEN 64
#define MQTT_KEEPALIVE 60
#define MQTT_CONNECT_TIMEOUT_MS 30000
#define TLS_SEC_TAG 1

K_THREAD_STACK_DEFINE(mqtt_zbus_stack_area, CONFIG_DASHIO_MQTT_TX_STACK_SIZE);
K_THREAD_STACK_DEFINE(mqtt_rx_stack_area, CONFIG_DASHIO_MQTT_RX_STACK_SIZE);

struct k_thread mqtt_zbus_thread_data;
struct k_thread mqtt_rx_thread_data;

ZBUS_SUBSCRIBER_DEFINE(mqtt_outbound_sub, 4);

/* MQTT client instance */
static struct mqtt_client mqtt_cli;
static struct sockaddr_storage broker_addr;
static struct zsock_pollfd mqtt_poll_fd;
static bool mqtt_connected = false;
static k_tid_t mqtt_rx_tid = 0;

/* MQTT buffers */
static uint8_t rx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
static uint8_t tx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
static char client_id[MQTT_CLIENT_ID_MAX_LEN];
static char subscription_topic[128]; /* Buffer for subscription topic */

void dashio_mqtt_tx_zbus_thread_function(void *p1, void *p2, void *p3);
void dashio_mqtt_rx_thread_function(void *p1, void *p2, void *p3);

static k_tid_t mqtt_tx_zbus_tid = 0;

/* Setup TLS */
static sec_tag_t sec_tag_list[] = { TLS_SEC_TAG };  // STATIC - persists beyond function


int dashio_mqtt_rx_msg(const char* mqtt_message, uint16_t mqtt_message_len);

static dashio_rx_message_t mqtt_parser;

static const char isrg_root_x1_cert_pem[] =
"-----BEGIN CERTIFICATE-----\n"
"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\n"
"V6LNQJ1+YiLa3hgn\n"
"-----END CERTIFICATE-----\n";


/* MQTT event handler */
static void dashio_mqtt_event_handler(struct mqtt_client *const cli, const struct mqtt_evt *evt)
{
    switch (evt->type) {
    case MQTT_EVT_CONNACK:
        if (evt->result == 0) {
            printk("MQTT client connected!\n");
            mqtt_connected = true;

            /* Subscribe to control topic after successful connection */
            int ret = dashio_mqtt_subscribe_topic(subscription_topic);
            if (ret != 0) {
                printk("Failed to subscribe to topic %s: %d\n", subscription_topic, ret);
            } else {
                printk("Subscribed to topic: %s\n", subscription_topic);
            }
        } else {
            printk("MQTT connect failed: %d\n", evt->result);
            mqtt_connected = false;
        }
        break;

    case MQTT_EVT_DISCONNECT:
        printk("MQTT client disconnected: %d\n", evt->result);
        mqtt_connected = false;
        break;

    case MQTT_EVT_PUBLISH:
        if (evt->param.publish.message.payload.len > 0) {
            // Process received message
            int processed = dashio_mqtt_rx_msg((const char*)evt->param.publish.message.payload.data,
                                      evt->param.publish.message.payload.len);
            printk("MQTT RX processed %d messages\n", processed);
        }
        break;

    case MQTT_EVT_PUBACK:
        printk("MQTT PUBACK received\n");
        break;

    case MQTT_EVT_SUBACK:
        printk("MQTT SUBACK received\n");
        break;

    case MQTT_EVT_PINGRESP:
        printk("MQTT PINGRESP received\n");
        break;

    default:
        printk("MQTT event: %d\n", evt->type);
        break;
    }
}

/* Setup TLS credentials *//* Setup TLS credentials */
static int dashio_mqtt_setup_tls_credentials(void)
{
    int ret;
    void *cred;
    size_t cred_len;

    printk("Adding TLS certificate (PEM format) to sec_tag %d (size: %d bytes)\n",
           TLS_SEC_TAG, sizeof(isrg_root_x1_cert_pem));

    tls_credential_delete(TLS_SEC_TAG, TLS_CREDENTIAL_CA_CERTIFICATE);

    ret = tls_credential_add(TLS_SEC_TAG, TLS_CREDENTIAL_CA_CERTIFICATE,
                           isrg_root_x1_cert_pem, sizeof(isrg_root_x1_cert_pem));
    if (ret < 0) {
        printk("ERROR: Failed to add CA certificate: %d\n", ret);
        return ret;
    }

    printk("TLS certificate added successfully\n");

    // // VERIFY it was stored
    // ret = tls_credential_get(TLS_SEC_TAG, TLS_CREDENTIAL_CA_CERTIFICATE,
    //                         &cred, &cred_len);
    // if (ret < 0) {
    //     printk("ERROR: Certificate verification failed - not in store! %d\n", ret);
    //     return ret;
    // }

    // printk("✓ Certificate verified in sec_tag %d (stored size: %zu bytes)\n",
    //        TLS_SEC_TAG, cred_len);
    return 0;
}

/* Initialize MQTT client configuration */
static int dashio_mqtt_client_configure(const char *username, const char *password)
{
    struct sockaddr_in *broker4 = (struct sockaddr_in *)&broker_addr;
    int ret;

    /* Generate unique client ID */
    snprintf(client_id, sizeof(client_id), "dashio_client_%08x",
             (unsigned int)sys_rand32_get());

    printk("MQTT Client ID: %s\n", client_id);

    /* Resolve broker address */
    memset(&broker_addr, 0, sizeof(broker_addr));
    broker4->sin_family = AF_INET;
    broker4->sin_port = htons(DASHIO_SERVER_PORT);

    /* Try hostname resolution */
    struct zsock_addrinfo hints = {
        .ai_family = AF_INET,
        .ai_socktype = SOCK_STREAM,
        .ai_protocol = IPPROTO_TCP
    };
    struct zsock_addrinfo *result;

    printk("Resolving hostname: %s\n", DASHIO_SERVER_URL);
    ret = zsock_getaddrinfo(DASHIO_SERVER_URL, NULL, &hints, &result);
    if (ret != 0) {
        printk("Failed to resolve hostname %s: %d (errno: %d)\n",
               DASHIO_SERVER_URL, ret, errno);
        return -ENOENT;
    }

    memcpy(broker4, result->ai_addr, result->ai_addrlen);
    broker4->sin_port = htons(DASHIO_SERVER_PORT);

    /* Print resolved IP address */
    char ip_str[INET_ADDRSTRLEN];
    zsock_inet_ntop(AF_INET, &broker4->sin_addr, ip_str, sizeof(ip_str));
    printk("Resolved %s to %s:%d\n", DASHIO_SERVER_URL, ip_str, DASHIO_SERVER_PORT);

    zsock_freeaddrinfo(result);

    /* Set MQTT connection parameters */
    mqtt_client_init(&mqtt_cli);

    /* Set MQTT connection parameters */
    mqtt_cli.broker = &broker_addr;
    mqtt_cli.evt_cb = dashio_mqtt_event_handler;
    mqtt_cli.client_id.utf8 = (uint8_t *)client_id;
    mqtt_cli.client_id.size = strlen(client_id);
    mqtt_cli.user_name = &(struct mqtt_utf8){
        .utf8 = (uint8_t *)username,
        .size = strlen(username)
    };
    mqtt_cli.password = &(struct mqtt_utf8){
        .utf8 = (uint8_t *)password,
        .size = strlen(password)
    };
    mqtt_cli.protocol_version = MQTT_VERSION_5_0;

    /* Set keep alive */
    mqtt_cli.keepalive = MQTT_KEEPALIVE;

    /* Setup buffers */
    mqtt_cli.rx_buf = rx_buffer;
    mqtt_cli.rx_buf_size = sizeof(rx_buffer);
    mqtt_cli.tx_buf = tx_buffer;
    mqtt_cli.tx_buf_size = sizeof(tx_buffer);

    /* Setup TLS */
    mqtt_cli.transport.type = MQTT_TRANSPORT_SECURE;

    struct mqtt_sec_config *tls_config = &mqtt_cli.transport.tls.config;

    // tls_config->peer_verify = TLS_PEER_VERIFY_NONE;
    // tls_config->cipher_list = NULL;
    // tls_config->sec_tag_list = NULL;
    // tls_config->sec_tag_count = 0;
    // tls_config->hostname = NULL;

    tls_config->peer_verify = TLS_PEER_VERIFY_REQUIRED;
    tls_config->cipher_list = NULL;
    tls_config->sec_tag_list = sec_tag_list;
    tls_config->sec_tag_count = 1;
    tls_config->hostname = DASHIO_SERVER_URL;

    /* Clean session for MQTT v5 */
    mqtt_cli.clean_session = 1;

    printk("TLS config: peer_verify=%d, hostname=%s, sec_tag=%d\n",
       tls_config->peer_verify, tls_config->hostname, sec_tag_list[0]);
       
    printk("MQTT client configured successfully\n");
    return 0;
}

/* Connect to MQTT broker */
static int dashio_mqtt_connect(void)
{
    int ret;

    printk("=== MQTT Connection Attempt ===\n");
    printk("  Protocol: MQTT v5.0\n");
    printk("  Transport: TLS (port %d)\n", DASHIO_SERVER_PORT);
    printk("  Server: %s\n", DASHIO_SERVER_URL);
    printk("  Client ID: %s\n", client_id);
    printk("  Username: %s\n", (char *)mqtt_cli.user_name);
    printk("  Keep-alive: %d seconds\n", mqtt_cli.keepalive);
    printk("  TLS Sec Tag: %d\n", TLS_SEC_TAG);
    printk("Calling mqtt_connect()...\n");

    ret = mqtt_connect(&mqtt_cli);

    printk("mqtt_connect() returned: %d\n", ret);

    if (ret != 0) {
        printk("ERROR: mqtt_connect() failed!\n");
        printk("  Return code: %d\n", ret);
        printk("  errno: %d\n", errno);
        printk("  strerror: %s\n", strerror(errno));

        /* Check if socket was created */
        if (mqtt_cli.transport.tcp.sock < 0) {
            printk("  Socket was NOT created (fd=%d)\n", mqtt_cli.transport.tcp.sock);
        } else {
            printk("  Socket WAS created (fd=%d)\n", mqtt_cli.transport.tcp.sock);
        }

        return ret;
    }

    /* Setup poll descriptor */
    mqtt_poll_fd.fd = mqtt_cli.transport.tcp.sock;
    mqtt_poll_fd.events = ZSOCK_POLLIN;

    printk("SUCCESS: MQTT connection initiated, socket fd=%d\n", mqtt_cli.transport.tcp.sock);
    printk("Waiting for CONNACK from broker...\n");
    return 0;
}


/* MQTT receive thread */
void dashio_mqtt_rx_thread_function(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    int ret;
    k_timeout_t poll_timeout = K_MSEC(MQTT_KEEPALIVE * 1000 / 2); // Half keepalive for ping

    printk("MQTT RX thread started\n");

    while (1) {
        if (!mqtt_connected) {
            k_msleep(1000);
            continue;
        }

        /* Poll for MQTT events */
        ret = zsock_poll(&mqtt_poll_fd, 1, k_ticks_to_ms_floor32(poll_timeout.ticks));

        if (ret < 0) {
            printk("Poll error: %d\n", errno);
            k_msleep(1000);
            continue;
        }

        if (ret == 0) {
            /* Timeout - send ping */
            ret = mqtt_ping(&mqtt_cli);
            if (ret != 0) {
                printk("Failed to send MQTT ping: %d\n", ret);
                mqtt_connected = false;
            }
            continue;
        }

        /* Process MQTT input */
        ret = mqtt_input(&mqtt_cli);
        if (ret != 0) {
            printk("MQTT input error: %d\n", ret);
            mqtt_connected = false;
        }

        /* Send any pending output */
        ret = mqtt_live(&mqtt_cli);
        if (ret != 0 && ret != -EAGAIN) {
            printk("MQTT live error: %d\n", ret);
            mqtt_connected = false;
        }
    }
}

/* Subscribe to MQTT topic */
int dashio_mqtt_subscribe_topic(const char *topic)
{
    struct mqtt_topic subscribe_topic = {
        .topic = {
            .utf8 = (uint8_t *)topic,
            .size = strlen(topic)
        },
        .qos = MQTT_QOS_1_AT_LEAST_ONCE
    };

    const struct mqtt_subscription_list subscription_list = {
        .list = &subscribe_topic,
        .list_count = 1,
        .message_id = sys_rand32_get()
    };

    return mqtt_subscribe(&mqtt_cli, &subscription_list);
}

/* Send MQTT message using the library's function */
static int dashio_mqtt_send(const char *topic, const char *payload, uint16_t payload_len, uint8_t qos)
{
    struct mqtt_publish_param param;

    param.message.topic.qos = qos;
    param.message.topic.topic.utf8 = (uint8_t *)topic;
    param.message.topic.topic.size = strlen(topic);
    param.message.payload.data = (uint8_t *)payload;
    param.message.payload.len = payload_len;
    param.message_id = sys_rand32_get();
    param.dup_flag = 0U;
    param.retain_flag = 0U;

    return mqtt_publish(&mqtt_cli, &param);
}

int dashio_mqtt_rx_msg(const char* mqtt_message, uint16_t mqtt_message_len) {

    int err;
    const char *remaining = mqtt_message;
    size_t remaining_len = mqtt_message_len;
    int messages_processed = 0;

    // Set connection info
    err = dashio_conn_mqtt_init(&mqtt_parser.dashio_connection);

    while (remaining_len > 0) {
        // Process fragment, get pointer to remaining data
        const char *next = dashio_message_append_fragment(&mqtt_parser, remaining, remaining_len);

        if (mqtt_parser.error_state != 0) {
            // Error occurred
            printk("Error processing fragment: %d", mqtt_parser.error_state);
            return -mqtt_parser.error_state;
        }

        if (next != NULL) {
            // Message completed
            messages_processed++;

            // Get the completed message structure
            const dashio_rx_msg_t* completed_msg = dashio_get_completed_rx_msg(&mqtt_parser);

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
            dashio_rx_message_reset(&mqtt_parser);
            dashio_conn_mqtt_init(&mqtt_parser.dashio_connection);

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

int mqtt_send_message_chunk(const char *mqtt_topic, const char *chunk, uint16_t chunk_len) {
    int err;
    int retry_count = 0;
    const int max_retries = 5;

    if (!mqtt_connected) {
        return -ENOTCONN;
    }

    do {
        err = dashio_mqtt_send(mqtt_topic, chunk, chunk_len, MQTT_QOS_1_AT_LEAST_ONCE);

        if (err < 0) {
            if (err == -EAGAIN || err == -EWOULDBLOCK) {
                retry_count++;
                if (retry_count < max_retries) {
                    printk("MQTT buffers full, retry %d/%d\n", retry_count, max_retries);
                    k_msleep(100 * retry_count);
                } else {
                    printk("Failed to send chunk after %d retries\n", max_retries);
                    return err;
                }
            } else {
                printk("Failed to send MQTT, err: %d\n", err);
                return err;
            }
        }
    } while (err < 0 && (err == -EAGAIN || err == -EWOULDBLOCK) && retry_count < max_retries);

    return 0;
}

int mqtt_send_chunky_message(const char *mqtt_topic, const char* message, uint16_t message_length) {
    if (message == NULL || message_length == 0) {
        return -EINVAL;
    }
    int ret;

    if (message_length <= CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH) {
        // Single message
        ret = mqtt_send_message_chunk(mqtt_topic, message, message_length);
        if (ret != 0) {
            printk("Failed to send MQTT err: %d\n", ret);
            return ret;
        }
        printk("--> MQTT Sent Length: %d to topic %s\n", message_length, mqtt_topic);
        return 0;
    } else {
        // Multiple chunks - send directly from original buffer
        int start = 0;
        int chunk_num = 0;

        while (start < message_length) {
            int chunk_size = (message_length - start > CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH) ?
                           CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH : (message_length - start);

            ret = mqtt_send_message_chunk(mqtt_topic, message + start, chunk_size);
            if (ret != 0) {
                printk("Failed to send MQTT chunk num: %d, err: %d\n", chunk_num, ret);
                return ret;
            }

            start += chunk_size;
            chunk_num++;
        }
    }
    printk("--> MQTT Sent Length: %d bytes to topic %s\n", message_length, mqtt_topic);
    return 0;
}

/* MQTT outbound message subscriber */
static void dashio_mqtt_outbound_subscriber(const struct zbus_channel *chan)
{
    dashio_tx_message_t *tx_msg;
    int ret;

    /* Get the message from the channel */
    ret = zbus_chan_read(chan, &tx_msg, K_MSEC(100));
    if (ret != 0) {
        printk("zbus read failed: %d\n", ret);
        return;
    }

    /* Check if this message is for MQTT connections using target_mask */
    uint32_t mqtt_mask = (1 << DASHIO_MQTT_CONN);
    if (!(tx_msg->target_mask & mqtt_mask)) {
        return; /* Not for MQTT */
    }

    char *mqtt_topic = tx_msg->dashio_to_connection.connection_id.mqtt_topic;
    /* Send the message via MQTT */
    ret = mqtt_send_chunky_message(mqtt_topic, tx_msg->message, tx_msg->message_length);
    if (ret != 0) {
        printk("Failed to send MQTT message err: %d\n", ret);
    }

    dashio_send_complete(DASHIO_MQTT_CONN);
}

/* Dedicated ZBus subscriber thread - handles ONLY outbound messages */
void dashio_mqtt_tx_zbus_thread_function(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    const struct zbus_channel *chan;
    int ret;

    printk("MQTT ZBus thread started\n");
    /* Handle ONLY outbound zbus messages */
    while (1) {
        // Wait for outbound zbus messages (blocking, no timeout)
        ret = zbus_sub_wait(&mqtt_outbound_sub, &chan, K_FOREVER);
        if (ret == 0) {
            dashio_mqtt_outbound_subscriber(chan);
        } else {
            // Small delay to prevent tight loop on persistent errors
            k_msleep(100);
        }
    }
}

void mqtt_task_cleanup(void) {
    // Disconnect MQTT client
    if (mqtt_connected) {
        mqtt_disconnect(&mqtt_cli, NULL);
        mqtt_connected = false;
    }

    // Abort threads
    if (mqtt_rx_tid) {
        k_thread_abort(mqtt_rx_tid);
        mqtt_rx_tid = 0;
    }
    if (mqtt_tx_zbus_tid) {
        k_thread_abort(mqtt_tx_zbus_tid);
        mqtt_tx_zbus_tid = 0;
    }
}

bool mqtt_conn_init(const char *device_id, const char *username, const char *password) {

    if (!device_id || !username || !password) {
        printk("MQTT device_id, username and password required\n");
        return false;
    }

    int ret = dashio_rx_message_init(&mqtt_parser);
    if (ret < 0) {
        printk("Failed to initialize MQTT parser: %d", ret);
        return false;
    }

    /* Give DNS resolver time to initialize */
    printk("Waiting for network to stabilize...\n");
    k_sleep(K_SECONDS(2));

    /* Create subscription topic: username/device_id/control */
    ret = snprintf(subscription_topic, sizeof(subscription_topic),
                   "%s/%s/control", username, device_id);
    if (ret >= sizeof(subscription_topic)) {
        printk("Subscription topic too long\n");
        return false;
    }
    printk("MQTT subscription topic: %s\n", subscription_topic);

    /* Setup TLS credentials */
    ret = dashio_mqtt_setup_tls_credentials();
    if (ret != 0) {
        printk("Failed to setup TLS credentials: %d\n", ret);
        return false;
    }

    /* Initialize MQTT client structure */
    mqtt_client_init(&mqtt_cli);

    /* Configure MQTT client parameters */
    ret = dashio_mqtt_client_configure(username, password);
    if (ret != 0) {
        printk("Failed to configure MQTT client: %d\n", ret);
        return false;
    }

    /* Connect to broker */
    ret = dashio_mqtt_connect();
    if (ret != 0) {
        printk("Failed to connect to MQTT broker: %d\n", ret);
        return false;
    }

    /* Create RX thread */
    mqtt_rx_tid = k_thread_create(
        &mqtt_rx_thread_data,
        mqtt_rx_stack_area,
        K_THREAD_STACK_SIZEOF(mqtt_rx_stack_area),
        dashio_mqtt_rx_thread_function,
        NULL, NULL, NULL,
        MQTT_CONN_PRIORITY,
        0,
        K_NO_WAIT
    );
    k_thread_name_set(mqtt_rx_tid, "DashIO MQTT RX");

    /* Create ZBus subscriber thread */
    mqtt_tx_zbus_tid = k_thread_create(
        &mqtt_zbus_thread_data,
        mqtt_zbus_stack_area,
        K_THREAD_STACK_SIZEOF(mqtt_zbus_stack_area),
        dashio_mqtt_tx_zbus_thread_function,
        NULL, NULL, NULL,
        MQTT_CONN_PRIORITY - 1, // Higher priority for outbound messages
        0,
        K_NO_WAIT
    );
    k_thread_name_set(mqtt_tx_zbus_tid, "DashIO MQTT ZBus");

    printk("MQTT connection init successful\n");
    return true;
}