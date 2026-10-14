/*
 * Copyright (c) 2025 DashIO Connect Ltd
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/zbus/zbus.h>
#include <dashio_rx_msg_parser.h>
#include <stdio.h>
#include <dashio_mqtt_conn.h>
#include <dashio_internals.h>
#include <dashio_led.h>
#include <zephyr/net/mqtt.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/tls_credentials.h>
#include <zephyr/random/random.h>
#include <string.h>
#include <errno.h>
#include <dashio.h>
#include <isrgrootx1.h>

LOG_MODULE_REGISTER(dashio_mqtt_conn, CONFIG_DASHIO_MQTT_LOG_LEVEL);

#define DASHIO_SERVER_URL        "dash.dashio.io"
#define DASHIO_SERVER_PORT       8883
#define MQTT_CLIENT_ID_MAX_LEN   64
#define MQTT_CREDENTIAL_MAX_LEN  64
#define MQTT_KEEPALIVE           60
#define MQTT_CONNECT_TIMEOUT_MS  30000
#define CA_CERT_TAG              1
#define CA_CERT_TAG_INTERMEDIATE 2

K_THREAD_STACK_DEFINE(mqtt_zbus_stack_area, CONFIG_DASHIO_MQTT_TX_STACK_SIZE);
K_THREAD_STACK_DEFINE(mqtt_rx_stack_area, CONFIG_DASHIO_MQTT_RX_STACK_SIZE);

struct k_thread mqtt_zbus_thread_data;
struct k_thread mqtt_rx_thread_data;

DASHIO_TX_QUEUE_DEFINE(mqtt_tx_queue, DASHIO_MQTT_CONN_BIT);

/* MQTT client instance */
static struct mqtt_client mqtt_cli;
static struct sockaddr_storage broker_addr;
static struct zsock_pollfd mqtt_poll_fd;
static bool mqtt_connected = false;
static k_tid_t mqtt_rx_tid = 0;

/* MQTT buffers */
static uint8_t mqtt_rx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
static uint8_t mqtt_tx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
static char client_id[MQTT_CLIENT_ID_MAX_LEN];

static char dash_sub_topic[128];  /* Buffer for subscription topic */
static char dash_send_topic[128]; /* Buffer for data topic */

void dashio_mqtt_tx_zbus_thread_function(void *p1, void *p2, void *p3);
void dashio_mqtt_rx_thread_function(void *p1, void *p2, void *p3);

static k_tid_t mqtt_tx_zbus_tid = 0;

/* Setup TLS */
static sec_tag_t sec_tag_list[] = {CA_CERT_TAG};

// int dashio_mqtt_rx_msg(const char* mqtt_message, uint16_t mqtt_message_len);

static dashio_rx_message_t mqtt_parser;

static struct mqtt_utf8 mqtt_user_name;
static struct mqtt_utf8 mqtt_password;
static char mqtt_user_name_buf[MQTT_CREDENTIAL_MAX_LEN];
static char mqtt_password_buf[MQTT_CREDENTIAL_MAX_LEN];

extern dashio_device_t dashio_device; // Declaration from dashio_connection_manager

// For Internal MQTT messages
dashio_rx_msg_t mqtt_msg;

/* Track whether the client is connected, and show it on the MQTT status LED */
static void mqtt_set_connected(bool connected)
{
	if (connected && !mqtt_connected) {
		dashio_led_connected(DASHIO_LED_MQTT);
	} else if (!connected && mqtt_connected) {
		dashio_led_disconnected(DASHIO_LED_MQTT);
	}
	mqtt_connected = connected;
}

static void send_mqtt_event(dashio_event_type mqtt_event)
{
	dashio_conn_mqtt_init(&mqtt_msg.dashio_from_connection, DASHIO_MQTT_MSG_NONE);
	send_event(&mqtt_msg, dashio_device.device_id_hash, DASHIO_EVENT_MQTT, mqtt_event);
}

/* MQTT event handler */
static void dashio_mqtt_event_handler(struct mqtt_client *const cli, const struct mqtt_evt *evt)
{
	switch (evt->type) {
	case MQTT_EVT_CONNACK:
		LOG_DBG("=== MQTT CONNACK Event ===");
		LOG_DBG("evt->result: %d", evt->result);
		LOG_DBG("return_code: 0x%02x", evt->param.connack.return_code);
		LOG_DBG("session_present: %d", evt->param.connack.session_present_flag);

		if (evt->result == 0) {
			LOG_DBG("MQTT client connected!");
			mqtt_set_connected(true);
			int ret = dashio_mqtt_subscribe_topic(dash_sub_topic);
			if (ret != 0) {
				LOG_ERR("Failed to subscribe to topic %s: %d", dash_sub_topic, ret);
			}
		} else {
			LOG_ERR("MQTT connect failed!");
			LOG_ERR("evt->result: %d", evt->result);
			send_mqtt_event(DASHIO_MQTT_EVT_DISCONNECTED);
			mqtt_set_connected(false);
		}
		break;

	case MQTT_EVT_DISCONNECT:
		LOG_DBG("MQTT client disconnected: %d", evt->result);
		send_mqtt_event(DASHIO_MQTT_EVT_DISCONNECTED);
		mqtt_set_connected(false);
		break;

	case MQTT_EVT_PUBLISH:
		const struct mqtt_publish_param *pub = &evt->param.publish;

		if (pub->message.payload.len > 0) {
			dashio_led_traffic(DASHIO_LED_MQTT);
			// Initialize connection info once at the start
			dashio_conn_mqtt_init(&mqtt_parser.dashio_connection, DASHIO_MQTT_MSG_DATA);

			uint8_t fragment_buf[256];
			uint32_t total_bytes_read = 0;
			uint32_t messages_processed = 0;
			uint32_t remaining_payload = pub->message.payload.len;

			while (remaining_payload > 0) {
				int chunk_size = (remaining_payload < sizeof(fragment_buf))
							 ? remaining_payload
							 : sizeof(fragment_buf);

				int bytes_read = mqtt_read_publish_payload_blocking(
					cli, fragment_buf, chunk_size);

				if (bytes_read < 0) {
					LOG_ERR("Failed to read payload chunk: %d", bytes_read);
					break;
				}

				if (bytes_read == 0) {
					break;
				}

				total_bytes_read += bytes_read;
				remaining_payload -= bytes_read;

				const char *remaining = (const char *)fragment_buf;
				size_t remaining_len = bytes_read;

				while (remaining_len > 0) {
					const char *next = dashio_message_append_fragment(
						&mqtt_parser, remaining, remaining_len);

					if (mqtt_parser.error_state != 0) {
						LOG_ERR("Error processing fragment: %d",
							mqtt_parser.error_state);
						goto publish_done;
					}

					if (next != NULL) {
						messages_processed++;

						const dashio_rx_msg_t *completed_msg =
							dashio_get_completed_rx_msg(&mqtt_parser);

						if (completed_msg &&
						    completed_msg->control_type !=
							    DASHIO_CONTROL_INVALID) {
							int err = send_rx_msg_to_dcm(completed_msg);
							if (err) {
								LOG_ERR("Failed to send message to "
									"DCM: %d",
									err);
							}
						}

						size_t consumed = next - remaining;

						// Reset for next message
						dashio_rx_message_reset(&mqtt_parser);
						dashio_conn_mqtt_init(
							&mqtt_parser.dashio_connection,
							DASHIO_MQTT_MSG_DATA);

						remaining = next;
						remaining_len -= consumed;
					} else {
						break;
					}
				}
			}

publish_done:
			LOG_DBG("MQTT RX: %d bytes read, %d messages processed", total_bytes_read,
				messages_processed);

			if (pub->message.topic.qos == MQTT_QOS_1_AT_LEAST_ONCE) {
				const struct mqtt_puback_param ack = {.message_id =
									      pub->message_id};
				mqtt_publish_qos1_ack(cli, &ack);
			} else if (pub->message.topic.qos == MQTT_QOS_2_EXACTLY_ONCE) {
				const struct mqtt_pubrec_param rec = {.message_id =
									      pub->message_id};
				mqtt_publish_qos2_receive(cli, &rec);
			}
		}
		break;

	case MQTT_EVT_PUBACK:
		/* Nothing handles publish acks, so don't queue an event for each one */
		LOG_DBG("MQTT PUBACK received");
		break;

	case MQTT_EVT_SUBACK:
		LOG_DBG("MQTT SUBACK received");
		send_mqtt_event(DASHIO_MQTT_EVT_CONNECTED);
		break;

	case MQTT_EVT_PINGRESP:
		LOG_DBG("MQTT PINGRESP received");
		break;

	default:
		LOG_DBG("MQTT event: %d", evt->type);
		break;
	}
}

/* Setup TLS credentials */ /* Setup TLS credentials */
static int dashio_mqtt_setup_tls_credentials(void)
{
	int ret;

	tls_credential_delete(CA_CERT_TAG, TLS_CREDENTIAL_CA_CERTIFICATE);

	ret = tls_credential_add(CA_CERT_TAG, TLS_CREDENTIAL_CA_CERTIFICATE, isrgrootx1_der,
				 isrgrootx1_der_len);
	if (ret < 0) {
		LOG_ERR("ERROR: Failed to add CA certificate: %d", ret);
		return ret;
	}
	tls_credential_delete(CA_CERT_TAG_INTERMEDIATE, TLS_CREDENTIAL_CA_CERTIFICATE);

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

	/* Resolve broker address */
	memset(&broker_addr, 0, sizeof(broker_addr));
	broker4->sin_family = AF_INET;
	broker4->sin_port = htons(DASHIO_SERVER_PORT);

	/* Try hostname resolution */
	struct zsock_addrinfo hints = {
		.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_protocol = IPPROTO_TCP};
	struct zsock_addrinfo *result;

	ret = zsock_getaddrinfo(DASHIO_SERVER_URL, NULL, &hints, &result);
	if (ret != 0) {
		LOG_ERR("Failed to resolve hostname %s: %d (errno: %d)", DASHIO_SERVER_URL, ret,
			errno);
		return -ENOENT;
	}

	memcpy(broker4, result->ai_addr, result->ai_addrlen);
	broker4->sin_port = htons(DASHIO_SERVER_PORT);

	/* Print resolved IP address */
	char ip_str[INET_ADDRSTRLEN];
	zsock_inet_ntop(AF_INET, &broker4->sin_addr, ip_str, sizeof(ip_str));

	zsock_freeaddrinfo(result);

	/* Set MQTT connection parameters */
	mqtt_client_init(&mqtt_cli);

	/* Kept for the client, which reads them on every (re)connect */
	if (strlen(username) >= sizeof(mqtt_user_name_buf) ||
	    strlen(password) >= sizeof(mqtt_password_buf)) {
		LOG_ERR("MQTT username or password longer than %d", MQTT_CREDENTIAL_MAX_LEN - 1);
		return -EINVAL;
	}
	strcpy(mqtt_user_name_buf, username);
	mqtt_user_name.utf8 = (uint8_t *)mqtt_user_name_buf;
	mqtt_user_name.size = strlen(username);

	strcpy(mqtt_password_buf, password);
	mqtt_password.utf8 = (uint8_t *)mqtt_password_buf;
	mqtt_password.size = strlen(password);

	/* Set MQTT connection parameters */
	mqtt_cli.broker = &broker_addr;
	mqtt_cli.evt_cb = dashio_mqtt_event_handler;
	mqtt_cli.client_id.utf8 = (uint8_t *)client_id;
	mqtt_cli.client_id.size = strlen(client_id);
	mqtt_cli.user_name = &mqtt_user_name;
	mqtt_cli.password = &mqtt_password;
	// mqtt_cli.protocol_version = MQTT_VERSION_5_0;
	mqtt_cli.protocol_version = MQTT_VERSION_3_1_1;

	/* Set keep alive */
	mqtt_cli.keepalive = MQTT_KEEPALIVE;

	/* Setup buffers */
	mqtt_cli.rx_buf = mqtt_rx_buffer;
	mqtt_cli.rx_buf_size = sizeof(mqtt_rx_buffer);
	mqtt_cli.tx_buf = mqtt_tx_buffer;
	mqtt_cli.tx_buf_size = sizeof(mqtt_tx_buffer);

	/* Setup TLS */
	mqtt_cli.transport.type = MQTT_TRANSPORT_SECURE;

	struct mqtt_sec_config *tls_config = &mqtt_cli.transport.tls.config;

	tls_config->peer_verify = TLS_PEER_VERIFY_OPTIONAL;
	tls_config->cipher_list = NULL;
	tls_config->sec_tag_list = sec_tag_list;
	tls_config->sec_tag_count = 2;
	tls_config->hostname = DASHIO_SERVER_URL;

	/* Clean session for MQTT v5 */
	mqtt_cli.clean_session = 1;

	LOG_DBG("TLS config: peer_verify=%d, hostname=%s, sec_tag=%d", tls_config->peer_verify,
		tls_config->hostname, sec_tag_list[0]);

	LOG_DBG("MQTT client configured successfully");
	return 0;
}

/* Connect to MQTT broker */
int dashio_mqtt_connect(void)
{
	int ret;

	ret = mqtt_connect(&mqtt_cli);
	if (ret != 0) {
		LOG_ERR("ERROR: mqtt_connect() failed!");
		LOG_ERR("  Return code: %d", ret);

		/* Check if socket was created */
		if (mqtt_cli.transport.tls.sock < 0) {
			LOG_ERR("  Socket was NOT created (fd=%d)", mqtt_cli.transport.tls.sock);
		} else {
			LOG_DBG("  Socket WAS created (fd=%d)", mqtt_cli.transport.tls.sock);
		}

		return ret;
	}

	/* Setup poll descriptor */
	mqtt_poll_fd.fd = mqtt_cli.transport.tls.sock;
	mqtt_poll_fd.events = ZSOCK_POLLIN;
	return 0;
}

void dashio_mqtt_rx_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	int ret;
	k_timeout_t poll_timeout = K_MSEC(MQTT_KEEPALIVE * 1000 / 2);

	LOG_INF("MQTT RX thread started");

	while (1) {
		/* Poll for MQTT events */
		ret = zsock_poll(&mqtt_poll_fd, 1, k_ticks_to_ms_floor32(poll_timeout.ticks));

		if (ret < 0) {
			LOG_ERR("Poll error: %d (errno: %d)", ret, errno);
			k_msleep(1000);
			continue;
		}

		if (ret == 0) {
			/* Timeout - send ping only if connected */
			if (mqtt_connected) {
				ret = mqtt_ping(&mqtt_cli);
				if (ret != 0) {
					LOG_ERR("Failed to send MQTT ping: %d", ret);
					mqtt_set_connected(false);
				}
			}
			continue;
		}

		/* CRITICAL: Check if POLLIN event actually occurred */
		if (mqtt_poll_fd.revents & ZSOCK_POLLIN) {
			ret = mqtt_input(&mqtt_cli);
			if (ret != 0 && ret != -EAGAIN) {
				LOG_ERR("MQTT input error: %d", ret);
				if (mqtt_connected) {
					mqtt_set_connected(false);
				}
			}

			/* Process output */
			mqtt_live(&mqtt_cli);
		}
		/* CRITICAL: Reset revents */
		mqtt_poll_fd.revents = 0;
	}
}

/* Subscribe to MQTT topic */
int dashio_mqtt_subscribe_topic(const char *topic)
{
	struct mqtt_topic subscribe_topics[] = {
		{.topic = {.utf8 = (uint8_t *)topic, .size = strlen(subscribe_topics->topic.utf8)},
		 .qos = MQTT_QOS_0_AT_MOST_ONCE}};

	const struct mqtt_subscription_list subscription_list = {
		.list = subscribe_topics, .list_count = 1, .message_id = sys_rand32_get()};

	return mqtt_subscribe(&mqtt_cli, &subscription_list);
}

/* Send MQTT message using the library's function */
static int dashio_mqtt_send(const char *topic, const char *payload, uint16_t payload_len,
			    uint8_t qos)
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

int mqtt_send_message_chunk(const char *mqtt_topic, const char *chunk, uint16_t chunk_len)
{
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
					LOG_ERR("MQTT buffers full, retry %d/%d", retry_count,
						max_retries);
					k_msleep(100 * retry_count);
				} else {
					LOG_ERR("Failed to send chunk after %d retries",
						max_retries);
					return err;
				}
			} else {
				LOG_ERR("Failed to send MQTT, err: %d", err);
				return err;
			}
		}
	} while (err < 0 && (err == -EAGAIN || err == -EWOULDBLOCK) && retry_count < max_retries);

	return 0;
}

int set_send_topic(char *dest)
{
	int ret = snprintk(dash_send_topic, sizeof(dash_send_topic), "%s/%s/%s",
			   (char *)mqtt_user_name.utf8, dashio_device.device_id, dest);
	if (ret >= (int)sizeof(dash_send_topic)) {
		return -1;
	}
	return ret;
}

int set_send_data_topic(void)
{
	return set_send_topic("data");
}

int set_send_alarm_topic(void)
{
	return set_send_topic("alarm");
}

int set_send_announce_topic(void)
{
	return set_send_topic("announce");
}

int mqtt_send_chunky_message(const char *mqtt_topic, const char *message, uint16_t message_length)
{
	if (message == NULL || message_length == 0) {
		return -EINVAL;
	}
	int ret;

	if (message_length <= CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH) {
		// Single message
		ret = mqtt_send_message_chunk(mqtt_topic, message, message_length);
		if (ret != 0) {
			LOG_ERR("Failed to send MQTT err: %d", ret);
			return ret;
		}
		LOG_INF("--> MQTT Sent Length: %d to topic %s", message_length, mqtt_topic);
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

			ret = mqtt_send_message_chunk(mqtt_topic, message + start, chunk_size);
			if (ret != 0) {
				LOG_ERR("Failed to send MQTT chunk num: %d, err: %d", chunk_num,
					ret);
				return ret;
			}

			start += chunk_size;
			chunk_num++;
		}
	}
	LOG_INF("--> MQTT Sent Length: %d bytes to topic %s", message_length, mqtt_topic);
	return 0;
}

/* Send an outbound message over MQTT, to the topic for its message type */
static void mqtt_send_tx_buf(struct net_buf *buf)
{
	const struct dashio_tx_meta *meta = dashio_tx_meta(buf);
	int ret;

	if (meta->to.connection == DASHIO_MQTT_CONN) {
		switch (meta->to.connection_id.dash_msg_type) {
		case DASHIO_MQTT_MSG_ALARM:
			ret = set_send_alarm_topic();
			break;
		case DASHIO_MQTT_MSG_ANNOUNCE:
			ret = set_send_announce_topic();
			break;
		case DASHIO_MQTT_MSG_DATA:
		default:
			ret = set_send_data_topic();
			break;
		}
	} else {
		ret = set_send_data_topic();
	}
	if (ret > 0) {
		dashio_led_traffic(DASHIO_LED_MQTT);
		ret = mqtt_send_chunky_message(dash_send_topic, (const char *)buf->data, buf->len);
		if (ret != 0) {
			LOG_ERR("Failed to send MQTT message err: %d", ret);
		}
	}
}

/* MQTT tx thread - sends the outbound messages */
void dashio_mqtt_tx_zbus_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	dashio_tx_queue_start(&mqtt_tx_queue);
	while (1) {
		struct net_buf *buf = dashio_tx_queue_get(&mqtt_tx_queue, K_FOREVER);

		if (buf != NULL) {
			mqtt_send_tx_buf(buf);
			net_buf_unref(buf);
		}
	}
}

void mqtt_task_cleanup(void)
{
	// Disconnect MQTT client
	if (mqtt_connected) {
		mqtt_disconnect(&mqtt_cli, NULL);
		mqtt_set_connected(false);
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

bool mqtt_conn_init(const char *username, const char *password)
{

	if (!username || !password) {
		return false;
	}

	int ret = dashio_rx_message_init(&mqtt_parser);
	if (ret < 0) {
		LOG_ERR("Failed to initialize MQTT parser: %d", ret);
		return false;
	}

	/* Give DNS resolver time to initialize */
	k_sleep(K_SECONDS(2));

	/* Setup TLS credentials */
	ret = dashio_mqtt_setup_tls_credentials();
	if (ret != 0) {
		LOG_ERR("Failed to setup TLS credentials: %d", ret);
		return false;
	}

	/* Configure MQTT client parameters */
	ret = dashio_mqtt_client_configure(username, password);
	if (ret != 0) {
		LOG_ERR("Failed to configure MQTT client: %d", ret);
		return false;
	}

	mqtt_msg.device_id_hash = dashio_device.device_id_hash;

	ret = snprintf(dash_sub_topic, sizeof(dash_sub_topic), "%s/%s/control",
		       (char *)mqtt_user_name.utf8, dashio_device.device_id);
	if (ret >= (int)sizeof(dash_sub_topic)) {
		LOG_ERR("Subscription topic too long");
		return false;
	}

	/* Connect to broker */
	ret = dashio_mqtt_connect();
	if (ret != 0) {
		LOG_ERR("Failed to connect to MQTT broker: %d", ret);
		return false;
	}

	/* Create RX thread */
	mqtt_rx_tid = k_thread_create(
		&mqtt_rx_thread_data, mqtt_rx_stack_area, K_THREAD_STACK_SIZEOF(mqtt_rx_stack_area),
		dashio_mqtt_rx_thread_function, NULL, NULL, NULL, MQTT_CONN_PRIORITY, 0, K_NO_WAIT);
#if IS_ENABLED(CONFIG_THREAD_NAME)
	k_thread_name_set(mqtt_rx_tid, "DashIO MQTT RX");
#endif
	/* Create ZBus subscriber thread */
	mqtt_tx_zbus_tid =
		k_thread_create(&mqtt_zbus_thread_data, mqtt_zbus_stack_area,
				K_THREAD_STACK_SIZEOF(mqtt_zbus_stack_area),
				dashio_mqtt_tx_zbus_thread_function, NULL, NULL, NULL,
				MQTT_CONN_PRIORITY - 1, // Higher priority for outbound messages
				0, K_NO_WAIT);
#if IS_ENABLED(CONFIG_THREAD_NAME)
	k_thread_name_set(mqtt_tx_zbus_tid, "DashIO MQTT ZBus");
#endif
	return true;
}
