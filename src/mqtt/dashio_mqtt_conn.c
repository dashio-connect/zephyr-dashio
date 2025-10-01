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
#define CA_CERT_TAG 1
#define CA_CERT_TAG_INTERMEDIATE 2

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
static sec_tag_t sec_tag_list[] = { CA_CERT_TAG };


int dashio_mqtt_rx_msg(const char* mqtt_message, uint16_t mqtt_message_len);

static dashio_rx_message_t mqtt_parser;

static struct mqtt_utf8 mqtt_user_name;
static struct mqtt_utf8 mqtt_password;

static const char isrg_root_x1_cert_pem[] =
"-----BEGIN CERTIFICATE-----\r\n"
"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\r\n"
"-----END CERTIFICATE-----\r\n";

static const char r12_intermediate_pem[] =
"-----BEGIN CERTIFICATE-----\r\n"
"MIIFBjCCAu6gAwIBAgIRAMISMktwqbSRcdxA9+KFJjwwDQYJKoZIhvcNAQELBQAw\r\n"
"TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh\r\n"
"cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMjQwMzEzMDAwMDAw\r\n"
"WhcNMjcwMzEyMjM1OTU5WjAzMQswCQYDVQQGEwJVUzEWMBQGA1UEChMNTGV0J3Mg\r\n"
"RW5jcnlwdDEMMAoGA1UEAxMDUjEyMIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIB\r\n"
"CgKCAQEA2pgodK2+lP474B7i5Ut1qywSf+2nAzJ+Npfs6DGPpRONC5kuHs0BUT1M\r\n"
"5ShuCVUxqqUiXXL0LQfCTUA83wEjuXg39RplMjTmhnGdBO+ECFu9AhqZ66YBAJpz\r\n"
"kG2Pogeg0JfT2kVhgTU9FPnEwF9q3AuWGrCf4yrqvSrWmMebcas7dA8827JgvlpL\r\n"
"Thjp2ypzXIlhZZ7+7Tymy05v5J75AEaz/xlNKmOzjmbGGIVwx1Blbzt05UiDDwhY\r\n"
"XS0jnV6j/ujbAKHS9OMZTfLuevYnnuXNnC2i8n+cF63vEzc50bTILEHWhsDp7CH4\r\n"
"WRt/uTp8n1wBnWIEwii9Cq08yhDsGwIDAQABo4H4MIH1MA4GA1UdDwEB/wQEAwIB\r\n"
"hjAdBgNVHSUEFjAUBggrBgEFBQcDAgYIKwYBBQUHAwEwEgYDVR0TAQH/BAgwBgEB\r\n"
"/wIBADAdBgNVHQ4EFgQUALUp8i2ObzHom0yteD763OkM0dIwHwYDVR0jBBgwFoAU\r\n"
"ebRZ5nu25eQBc4AIiMgaWPbpm24wMgYIKwYBBQUHAQEEJjAkMCIGCCsGAQUFBzAC\r\n"
"hhZodHRwOi8veDEuaS5sZW5jci5vcmcvMBMGA1UdIAQMMAowCAYGZ4EMAQIBMCcG\r\n"
"A1UdHwQgMB4wHKAaoBiGFmh0dHA6Ly94MS5jLmxlbmNyLm9yZy8wDQYJKoZIhvcN\r\n"
"AQELBQADggIBAI910AnPanZIZTKS3rVEyIV29BWEjAK/duuz8eL5boSoVpHhkkv3\r\n"
"4eoAeEiPdZLj5EZ7G2ArIK+gzhTlRQ1q4FKGpPPaFBSpqV/xbUb5UlAXQOnkHn3m\r\n"
"FVj+qYv87/WeY+Bm4sN3Ox8BhyaU7UAQ3LeZ7N1X01xxQe4wIAAE3JVLUCiHmZL+\r\n"
"qoCUtgYIFPgcg350QMUIWgxPXNGEncT921ne7nluI02V8pLUmClqXOsCwULw+PVO\r\n"
"ZCB7qOMxxMBoCUeL2Ll4oMpOSr5pJCpLN3tRA2s6P1KLs9TSrVhOk+7LX28NMUlI\r\n"
"usQ/nxLJID0RhAeFtPjyOCOscQBA53+NRjSCak7P4A5jX7ppmkcJECL+S0i3kXVU\r\n"
"y5Me5BbrU8973jZNv/ax6+ZK6TM8jWmimL6of6OrX7ZU6E2WqazzsFrLG3o2kySb\r\n"
"zlhSgJ81Cl4tv3SbYiYXnJExKQvzf83DYotox3f0fwv7xln1A2ZLplCb0O+l/AK0\r\n"
"YE0DS2FPxSAHi0iwMfW2nNHJrXcY3LLHD77gRgje4Eveubi2xxa+Nmk/hmhLdIET\r\n"
"iVDFanoCrMVIpQ59XWHkzdFmoHXHBV7oibVjGSO7ULSQ7MJ1Nz51phuDJSgAIU7A\r\n"
"0zrLnOrAj/dfrlEWRhCvAgbuwLZX1A2sjNjXoPOHbsPiy+lO1KF8/XY7\r\n"
"-----END CERTIFICATE-----\r\n";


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

    tls_credential_delete(CA_CERT_TAG, TLS_CREDENTIAL_CA_CERTIFICATE);

    ret = tls_credential_add(CA_CERT_TAG, TLS_CREDENTIAL_CA_CERTIFICATE,
                           isrg_root_x1_cert_pem, sizeof(isrg_root_x1_cert_pem));
    if (ret < 0) {
        printk("ERROR: Failed to add CA certificate: %d\n", ret);
        return ret;
    }
    tls_credential_delete(CA_CERT_TAG_INTERMEDIATE, TLS_CREDENTIAL_CA_CERTIFICATE);

    printk("Adding R12 intermediate...\n");
    ret = tls_credential_add(CA_CERT_TAG_INTERMEDIATE,
                           TLS_CREDENTIAL_CA_CERTIFICATE,
                           r12_intermediate_pem,
                           sizeof(r12_intermediate_pem));
    if (ret < 0) {
        printk("Failed to add intermediate: %d\n", ret);
        return ret;
    }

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

    mqtt_user_name.utf8 = (uint8_t *)safe_strdup(username);
    mqtt_user_name.size = strlen(username);

    mqtt_password.utf8 = (uint8_t *)safe_strdup(password);
    mqtt_password.size = strlen(password);

    /* Set MQTT connection parameters */
    mqtt_cli.broker = &broker_addr;
    mqtt_cli.evt_cb = dashio_mqtt_event_handler;
    mqtt_cli.client_id.utf8 = (uint8_t *)client_id;
    mqtt_cli.client_id.size = strlen(client_id);
    mqtt_cli.user_name = &mqtt_user_name;
    mqtt_cli.password = &mqtt_password;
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
    ret = tls_init();
	if (ret != 0) {
		LOG_ERR("TLS init error");
		return ret;
	}
    struct mqtt_sec_config *tls_config = &mqtt_cli.transport.tls.config;

    mbedtls_ssl_conf_authmode(tls_config, TLS_PEER_VERIFY_NONE);
    // tls_config->peer_verify = TLS_PEER_VERIFY_NONE;
    // tls_config->cipher_list = NULL;
    // tls_config->sec_tag_list = NULL;
    // tls_config->sec_tag_count = 0;
    // tls_config->hostname = NULL;

    tls_config->peer_verify = TLS_PEER_VERIFY_REQUIRED;
    tls_config->cipher_list = NULL;
    tls_config->sec_tag_list = sec_tag_list;
    tls_config->sec_tag_count = 2;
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
    printk("  Username: %s\n", (char *)mqtt_cli.user_name->utf8);
    printk("  Keep-alive: %d seconds\n", mqtt_cli.keepalive);
    printk("  TLS CA Tag: %d\n", CA_CERT_TAG);
    printk("Calling mqtt_connect()...\n");

    ret = mqtt_connect(&mqtt_cli);

    printk("mqtt_connect() returned: %d\n", ret);

    if (ret != 0) {
        printk("ERROR: mqtt_connect() failed!\n");
        printk("  Return code: %d\n", ret);
        printk("  errno: %d\n", errno);
        printk("  strerror: %s\n", strerror(errno));

        /* Check if socket was created */
        if (mqtt_cli.transport.tls.sock < 0) {
            printk("  Socket was NOT created (fd=%d)\n", mqtt_cli.transport.tls.sock);
        } else {
            printk("  Socket WAS created (fd=%d)\n", mqtt_cli.transport.tls.sock);
        }

        return ret;
    }

    /* Setup poll descriptor */
    mqtt_poll_fd.fd = mqtt_cli.transport.tls.sock;
    mqtt_poll_fd.events = ZSOCK_POLLIN;

    printk("SUCCESS: MQTT connection initiated, socket fd=%d\n", mqtt_cli.transport.tls.sock);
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