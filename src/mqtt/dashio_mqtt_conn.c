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
#if IS_ENABLED(CONFIG_DASHIO_CERT)
#include <dashio_cert.h>
#endif
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
#include <dashio_installation.h>
#endif

LOG_MODULE_REGISTER(dashio_mqtt_conn, CONFIG_DASHIO_MQTT_LOG_LEVEL);

/* The TLS handshake with the Dash server peaks at about 26.7 KB of Mbed TLS heap (ESP32-S3) */
#if CONFIG_MBEDTLS_HEAP_SIZE < 28672
#warning "CONFIG_MBEDTLS_HEAP_SIZE is too small to verify the Dash server's certificate: MQTT won't connect. Leave it to CONFIG_DASHIO_MQTT_MBEDTLS_HEAP_SIZE (32768)."
#endif

#define DASHIO_SERVER_URL        "dash.dashio.io"
#define DASHIO_SERVER_PORT       8883
#define MQTT_CLIENT_ID_MAX_LEN   64
#define MQTT_CREDENTIAL_MAX_LEN  64
#define MQTT_KEEPALIVE           60
#define MQTT_CONNECT_TIMEOUT_MS  30000
#define MQTT_RETRY_MIN_S         1
#define MQTT_RETRY_MAX_S         300
#define MQTT_FLUSH_TIMEOUT_S     5 // Sending what's queued before a deliberate disconnect
#define SUB_REFUSED_RETRY_MAX_S  3600 // The control topic refused, with no prefix to go back to

/* What the MQTT thread waits for before connecting */
#define MQTT_NETWORK_UP          BIT(0)
#define MQTT_ENABLED             BIT(1)
#define MQTT_CAN_RUN             (MQTT_NETWORK_UP | MQTT_ENABLED)
#define MQTT_RETRY_NOW           BIT(2) // Something changed: don't wait out the backoff
#define MQTT_RESTART             BIT(3) // End the session and start another, e.g. with a certificate
#define CA_CERT_TAG              1
#define CA_CERT_TAG_INTERMEDIATE 2
#define CERT_TAG                 3 // The device's certificate login: the DashIO Server CA, the
				   // certificate and its key

/* The certificate login (CONFIG_DASHIO_CERT): its own listener, which checks the device's
 * certificate. In PENDING, a refused certificate falls back to the password for an hour. */
#define DASHIO_CERT_SERVER_PORT  8885
#define CERT_FALLBACK_MS         (60 * 60 * 1000)
#define CERT_RETRY_MAX_S         3600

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
static bool mqtt_session_over;  // Set by the event handler when the session can't go on
static bool mqtt_socket_closed; // Set by the event handler once the client has disconnected
static bool mqtt_sub_refused;   // The broker refused the control topic
static bool mqtt_sub_stranded;  // ... with no prefix to go back to: back off to an hour
static K_EVENT_DEFINE(mqtt_state);
static bool mqtt_wanted = true;           // dashio_mqtt_enable()
static bool mqtt_configured;              // mqtt_conn_init() has set up the client
static K_MUTEX_DEFINE(mqtt_session_lock); // Held while a session runs
static k_tid_t mqtt_rx_tid = 0;

/* MQTT buffers */
static uint8_t DASHIO_PSRAM_BSS mqtt_rx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
static uint8_t DASHIO_PSRAM_BSS mqtt_tx_buffer[CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH];
static char client_id[MQTT_CLIENT_ID_MAX_LEN];

/* This session's topics go under the owner's username, or an installation's account */
static char topic_prefix[MQTT_CREDENTIAL_MAX_LEN];
static char dash_sub_topic[128];  /* Buffer for subscription topic */
static char dash_send_topic[128]; /* Buffer for data topic */

/* OFFLINE on the data topic: the will, and sent when the device disconnects on purpose */
static char offline_topic[128];
static char offline_msg[DASHIO_MAX_DEVICE_ID_LEN + 10];
static struct mqtt_topic will_topic;
static struct mqtt_utf8 will_message;

void dashio_mqtt_tx_zbus_thread_function(void *p1, void *p2, void *p3);
static int set_session_topics(const char *prefix);
static int set_owner_topics(void);
static int dashio_mqtt_send(const char *topic, const char *payload, uint16_t payload_len,
			    uint8_t qos);
void dashio_mqtt_rx_thread_function(void *p1, void *p2, void *p3);

static k_tid_t mqtt_tx_zbus_tid = 0;

/* Setup TLS */
static sec_tag_t sec_tag_list[] = {CA_CERT_TAG};
static uint16_t server_port = DASHIO_SERVER_PORT; // This session's

#if IS_ENABLED(CONFIG_DASHIO_CERT)
static sec_tag_t cert_sec_tag_list[] = {CERT_TAG};
static char cert_client_id[sizeof("d-") + DASHIO_MAX_DEVICE_ID_LEN];
static bool session_cert;     // This session logs in with the certificate
static bool cert_refused;     // The last certificate login's handshake was refused
static int64_t cert_retry_at; // PENDING, after a refusal: when to try the certificate again
/* The credentials' buffers: tls_credential_add() keeps a pointer to each, not a copy */
#if defined(DASHIO_TLS_PSA_KEY)
static psa_key_id_t cert_key_id;
#else
static uint8_t cert_key_der[DASHIO_CERT_KEY_DER_MAX_LEN]; // For TLS sockets that can't use PSA keys
#endif
#endif

// int dashio_mqtt_rx_msg(const char* mqtt_message, uint16_t mqtt_message_len);

static dashio_rx_message_t mqtt_parser;

static struct mqtt_utf8 mqtt_user_name;
static struct mqtt_utf8 mqtt_password;
static char mqtt_user_name_buf[MQTT_CREDENTIAL_MAX_LEN];
static char mqtt_password_buf[MQTT_CREDENTIAL_MAX_LEN];

extern dashio_device_t dashio_device; // Declaration from dashio_connection_manager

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

static void send_mqtt_event(enum dashio_app_event event, int64_t value)
{
	dashio_connection_t conn;

	dashio_conn_mqtt_init(&conn, DASHIO_MQTT_MSG_NONE);
	dashio_app_event(event, &conn, value);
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
#if IS_ENABLED(CONFIG_DASHIO_CERT)
			if (session_cert) {
				cert_refused = false;
				LOG_INF("Logged in with the certificate");
			}
#endif
			mqtt_set_connected(true);
			int ret = dashio_mqtt_subscribe_topic(dash_sub_topic);
			if (ret != 0) {
				LOG_ERR("Failed to subscribe to topic %s: %d", dash_sub_topic, ret);
			}
		} else {
			LOG_ERR("MQTT connection refused: %d", evt->result);
			mqtt_session_over = true;
			if (evt->result != MQTT_SERVER_UNAVAILABLE) { // Only new settings fix the others
				send_mqtt_event(DASHIO_APP_EVT_SERVER_LOGIN_REFUSED, evt->result);
			}
		}
		break;

	case MQTT_EVT_DISCONNECT:
		LOG_DBG("MQTT client disconnected: %d", evt->result);
		if (mqtt_connected) {
			send_mqtt_event(DASHIO_APP_EVT_MQTT_DISCONNECTED, 0);
		}
		mqtt_set_connected(false);
		mqtt_session_over = true;
		mqtt_socket_closed = true;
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

				messages_processed += dashio_rx_feed(
					&mqtt_parser, (const char *)fragment_buf, bytes_read);
			}
			/* A publish holds whole messages, the last one perhaps without its '\n' */
			messages_processed += dashio_rx_feed(&mqtt_parser, "\n", 1);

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

	case MQTT_EVT_SUBACK: {
		const struct mqtt_suback_param *suback = &evt->param.suback;

		LOG_DBG("MQTT SUBACK received");
		if (evt->result != 0 || (suback->return_codes.len > 0 &&
					 suback->return_codes.data[0] == MQTT_SUBACK_FAILURE)) {
			/* No rows for the topic under this prefix: during a move, go back */
			LOG_WRN("The broker refused %s (%d, 0x%02x)", dash_sub_topic, evt->result,
				suback->return_codes.len > 0 ? suback->return_codes.data[0] : 0);
			mqtt_sub_refused = true;
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
			mqtt_sub_stranded = !dashio_installation_topic_refused();
#else
			mqtt_sub_stranded = true;
#endif
			break;
		}
		mqtt_sub_stranded = false;
		send_mqtt_event(DASHIO_APP_EVT_MQTT_CONNECTED, 0);
	} break;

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

#if IS_ENABLED(CONFIG_DASHIO_CERT)
/* The certificate, its CA and key, for this session: they change when a new one is installed */
static int load_cert_credentials(void)
{
	const uint8_t *crt;
	const uint8_t *ca;
	size_t crt_len;
	size_t ca_len;
	int ret;

	crt = dashio_cert_crt(&crt_len);
	ca = dashio_cert_ca(&ca_len);
	if (crt == NULL) {
		return -ENOENT;
	}
	(void)tls_credential_delete(CERT_TAG, TLS_CREDENTIAL_CA_CERTIFICATE);
	(void)tls_credential_delete(CERT_TAG, TLS_CREDENTIAL_PUBLIC_CERTIFICATE);
#if defined(DASHIO_TLS_PSA_KEY)
	cert_key_id = dashio_cert_key_id();
	(void)tls_credential_delete(CERT_TAG, TLS_CREDENTIAL_PRIVATE_KEY_PSA);
	ret = tls_credential_add(CERT_TAG, TLS_CREDENTIAL_PRIVATE_KEY_PSA, &cert_key_id,
				 sizeof(cert_key_id));
#else
	int key_len = dashio_cert_export_key(cert_key_der, sizeof(cert_key_der));

	(void)tls_credential_delete(CERT_TAG, TLS_CREDENTIAL_PRIVATE_KEY);
	ret = key_len < 0 ? key_len
			  : tls_credential_add(CERT_TAG, TLS_CREDENTIAL_PRIVATE_KEY, cert_key_der,
					       key_len);
#endif
	if (ret == 0) {
		ret = tls_credential_add(CERT_TAG, TLS_CREDENTIAL_CA_CERTIFICATE, ca, ca_len);
	}
	if (ret == 0) {
		ret = tls_credential_add(CERT_TAG, TLS_CREDENTIAL_PUBLIC_CERTIFICATE, crt, crt_len);
	}
	return ret;
}
#endif

/*
 * The login for this session: the certificate on its listener in CERT, and in PENDING unless it
 * was refused in the last hour; otherwise the password. Returns -ENOENT if there's no usable login.
 */
static int choose_login(void)
{
	struct mqtt_sec_config *tls_config = &mqtt_cli.transport.tls.config;

#if IS_ENABLED(CONFIG_DASHIO_CERT)
	struct dashio_cert_info info;

	dashio_cert_get_info(&info);
	session_cert = info.state == DASHIO_CERT_STATE_CERT ||
		       (info.state == DASHIO_CERT_STATE_PENDING && k_uptime_get() >= cert_retry_at);
	if (session_cert) {
		int err = load_cert_credentials();

		if (err) {
			LOG_ERR("Certificate login not set up: %d", err);
			session_cert = false;
			if (info.state == DASHIO_CERT_STATE_CERT) {
				return -ENOENT;
			}
		}
	}
	if (session_cert) {
		snprintk(cert_client_id, sizeof(cert_client_id), "d-%s", dashio_device.device_id);
		mqtt_cli.client_id.utf8 = (uint8_t *)cert_client_id;
		mqtt_cli.client_id.size = strlen(cert_client_id);
		mqtt_cli.user_name = NULL; // The broker takes the device's identity from the certificate
		mqtt_cli.password = NULL;
		tls_config->sec_tag_list = cert_sec_tag_list;
		tls_config->sec_tag_count = ARRAY_SIZE(cert_sec_tag_list);
		server_port = DASHIO_CERT_SERVER_PORT;
#if IS_ENABLED(CONFIG_DASHIO_INSTALLATION)
		char prefix[DASHIO_INS_PREFIX_LEN];

		if (dashio_installation_topic_prefix(prefix, sizeof(prefix)) == 0) {
			LOG_INF("Topics under installation %s", prefix);
			return set_session_topics(prefix);
		}
#endif
		return set_owner_topics();
	}
#endif
	mqtt_cli.client_id.utf8 = (uint8_t *)client_id;
	mqtt_cli.client_id.size = strlen(client_id);
	mqtt_cli.user_name = &mqtt_user_name;
	mqtt_cli.password = &mqtt_password;
	tls_config->sec_tag_list = sec_tag_list;
	tls_config->sec_tag_count = ARRAY_SIZE(sec_tag_list);
	server_port = DASHIO_SERVER_PORT;
	return set_owner_topics();
}

#if IS_ENABLED(CONFIG_DASHIO_CERT)
/* The broker refused the certificate (revoked, expired, or not one it knows), or it can't be used */
static void certificate_refused(int err)
{
	struct dashio_cert_info info;

	dashio_cert_get_info(&info);
	if (err != -ECONNABORTED) {
		LOG_ERR("Certificate login can't connect: %d", err);
	}
	dashio_cert_set_last_error(DASHIO_CRT_HANDSHAKE_REFUSED);
	send_mqtt_event(DASHIO_APP_EVT_SERVER_LOGIN_REFUSED, DASHIO_CRT_HANDSHAKE_REFUSED);
	if (info.state == DASHIO_CERT_STATE_CERT && dashio_cert_rollback() == 0) {
		k_event_post(&mqtt_state, MQTT_RETRY_NOW); // The certificate it renewed
		return;
	}
	cert_refused = true;
	if (info.state == DASHIO_CERT_STATE_PENDING) {
		LOG_WRN("Certificate refused: the password for an hour");
		cert_retry_at = k_uptime_get() + CERT_FALLBACK_MS;
		k_event_post(&mqtt_state, MQTT_RETRY_NOW);
	} else {
		LOG_WRN("Certificate refused: it needs a new one");
	}
}
#endif

/*
 * The topics the Dash server sends this device's messages on, and the will's, under @prefix: the
 * owner's username, or the installation's account for a certificate session in one
 */
static int set_session_topics(const char *prefix)
{
	int ret = snprintk(dash_sub_topic, sizeof(dash_sub_topic), "%s/%s/control", prefix,
			   dashio_device.device_id);
	int len = snprintk(offline_topic, sizeof(offline_topic), "%s/%s/data", prefix,
			   dashio_device.device_id);

	if (ret < 0 || ret >= (int)sizeof(dash_sub_topic) || len < 0 ||
	    len >= (int)sizeof(offline_topic) || strlen(prefix) >= sizeof(topic_prefix)) {
		LOG_ERR("MQTT topic prefix too long");
		return -EINVAL;
	}
	strcpy(topic_prefix, prefix);
	will_topic.topic.utf8 = (uint8_t *)offline_topic;
	will_topic.topic.size = strlen(offline_topic);
	return 0;
}

/* Topics under the owner's username: a password login, or a certificate outside an installation */
static int set_owner_topics(void)
{
	return set_session_topics((char *)mqtt_user_name.utf8);
}

/* Initialize MQTT client configuration */
static int dashio_mqtt_client_configure(const char *username, const char *password)
{
	/* Generate unique client ID */
	snprintf(client_id, sizeof(client_id), "dashio_client_%08x",
		 (unsigned int)sys_rand32_get());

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

	/* If the connection is lost, the Dash server publishes OFFLINE for the device, on the data
	 * topic (set_session_topics()) */
	snprintk(offline_msg, sizeof(offline_msg), "\t%s\tOFFLINE\n", dashio_device.device_id);
	will_topic.qos = MQTT_QOS_1_AT_LEAST_ONCE;
	will_message.utf8 = (uint8_t *)offline_msg;
	will_message.size = strlen(offline_msg);
	mqtt_cli.will_topic = &will_topic;
	mqtt_cli.will_message = &will_message;
	mqtt_cli.will_retain = 0;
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

	/* The server's chain (YR2, Root YR cross-signed by ISRG Root X1) must verify. Checking its
	 * 4096-bit RSA signatures takes the TLS heap to about 26.7 KB: with too small a heap the
	 * check fails as "not trusted" (flags 0x08), so the device can't connect. Certificate
	 * dates aren't checked: the clock is only set by the Dash server, after connecting. */
	tls_config->peer_verify = TLS_PEER_VERIFY_REQUIRED;
	tls_config->cipher_list = NULL;
	tls_config->sec_tag_list = sec_tag_list;
	tls_config->sec_tag_count = ARRAY_SIZE(sec_tag_list);
	tls_config->hostname = DASHIO_SERVER_URL;

	/* Clean session for MQTT v5 */
	mqtt_cli.clean_session = 1;

	LOG_DBG("TLS config: peer_verify=%d, hostname=%s, sec_tag=%d", tls_config->peer_verify,
		tls_config->hostname, sec_tag_list[0]);

	LOG_DBG("MQTT client configured successfully");
	return 0;
}

/* Look up the Dash server's address, on each connection as it may change */
static int resolve_broker(void)
{
	struct sockaddr_in *broker4 = (struct sockaddr_in *)&broker_addr;
	struct zsock_addrinfo hints = {
		.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_protocol = IPPROTO_TCP};
	struct zsock_addrinfo *result;
	int ret = zsock_getaddrinfo(DASHIO_SERVER_URL, NULL, &hints, &result);

	if (ret != 0) {
		LOG_WRN("Can't resolve %s: %d (errno %d)", DASHIO_SERVER_URL, ret,
			ret == DNS_EAI_SYSTEM ? errno : 0);
		return -EHOSTUNREACH;
	}
	memset(&broker_addr, 0, sizeof(broker_addr));
	memcpy(broker4, result->ai_addr, MIN(result->ai_addrlen, sizeof(broker_addr)));
	broker4->sin_port = htons(server_port);
	zsock_freeaddrinfo(result);
	return 0;
}

/*
 * Connect to the Dash server and keep the connection alive, until it fails, the broker ends it, or
 * the network goes down or MQTT is disabled. Returns 0 if the connection was made.
 */
static int mqtt_session(void)
{
	int64_t connect_deadline = k_uptime_get() + MQTT_CONNECT_TIMEOUT_MS;
	bool connected = false;
	int err = choose_login();

	if (err == 0) {
		err = resolve_broker();
	}
	if (err) {
		return err;
	}
	mqtt_session_over = false;
	mqtt_socket_closed = false;
	mqtt_sub_refused = false;
	err = mqtt_connect(&mqtt_cli);
	if (err) {
		LOG_WRN("MQTT connect failed: %d", err);
#if IS_ENABLED(CONFIG_DASHIO_CERT)
		/* A failed TLS handshake is -ECONNABORTED, credentials the TLS stack rejects
		 * -EINVAL. Others, e.g. -ENOENT with no free network context just after a
		 * restart, are retried like any failed connect. */
		if (session_cert && (err == -ECONNABORTED || err == -EINVAL)) {
			certificate_refused(err);
		}
#endif
		return err;
	}
	mqtt_poll_fd.fd = mqtt_cli.transport.tls.sock;
	mqtt_poll_fd.events = ZSOCK_POLLIN;

	while ((k_event_test(&mqtt_state, MQTT_CAN_RUN) == MQTT_CAN_RUN) && !mqtt_session_over &&
	       !k_event_test(&mqtt_state, MQTT_RESTART)) {
#if IS_ENABLED(CONFIG_DASHIO_CERT)
		if (!session_cert && connected && cert_retry_at != 0 &&
		    k_uptime_get() >= cert_retry_at) {
			LOG_INF("Trying the certificate again");
			cert_retry_at = 0;
			break; // Ends on purpose, then a new session tries it
		}
#endif
		/* Wake at least each second, to notice the network going down */
		int timeout = CLAMP(mqtt_keepalive_time_left(&mqtt_cli), 0, 1000);
		int ret = zsock_poll(&mqtt_poll_fd, 1, timeout);

		if (ret < 0) {
			err = -errno;
			break;
		}
		if (ret > 0) {
			if (mqtt_poll_fd.revents & ZSOCK_POLLIN) {
				ret = mqtt_input(&mqtt_cli);
				if (ret != 0 && ret != -EAGAIN) {
					err = ret;
					break;
				}
			}
			if (mqtt_poll_fd.revents &
			    (ZSOCK_POLLERR | ZSOCK_POLLHUP | ZSOCK_POLLNVAL)) {
				err = -ENOTCONN;
				break;
			}
		}
		if (mqtt_sub_refused) {
			/* Nothing reaches the device: end cleanly (no will), and back off unless
			 * it goes back to the prefix it came from */
			(void)mqtt_disconnect(&mqtt_cli, NULL);
			err = -EACCES;
			break;
		}
		if (mqtt_connected) {
			connected = true;
		} else if (k_uptime_get() > connect_deadline) {
			err = -ETIMEDOUT;
			break;
		}
		ret = mqtt_live(&mqtt_cli); // Pings when the keepalive is due
		if (ret != 0 && ret != -EAGAIN) {
			err = ret;
			break;
		}
	}
	if (mqtt_connected && !err && !mqtt_session_over &&
	    k_event_test(&mqtt_state, MQTT_NETWORK_UP)) {
		/* Ended on purpose (MQTT turned off, or a new login): send what's queued (e.g. the
		 * layout the server asked for), say so, then disconnect cleanly, so the server
		 * doesn't also publish the will */
		if (dashio_tx_queue_flush(&mqtt_tx_queue, K_SECONDS(MQTT_FLUSH_TIMEOUT_S)) != 0) {
			LOG_WRN("MQTT messages still queued at the disconnect");
		}
		(void)dashio_mqtt_send(offline_topic, offline_msg, strlen(offline_msg),
				       MQTT_QOS_0_AT_MOST_ONCE);
		(void)mqtt_disconnect(&mqtt_cli, NULL);
	}
	if (!mqtt_socket_closed) {
		mqtt_abort(&mqtt_cli); // Closes the socket; the handler reports the disconnect
	}
	if (err) {
		LOG_WRN("MQTT connection ended: %d", err);
	}
	if (err == -EACCES) {
		return err; // Connected, but the control topic was refused: back off
	}
	return connected ? 0 : (err ? err : -ECONNREFUSED);
}

/* The MQTT thread: connects when the network is up and MQTT enabled, and reconnects with backoff */
void dashio_mqtt_rx_thread_function(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	uint32_t retry_s = MQTT_RETRY_MIN_S;

	LOG_INF("MQTT thread started");
	while (1) {
		k_event_wait_all(&mqtt_state, MQTT_CAN_RUN, false, K_FOREVER);
		k_event_clear(&mqtt_state, MQTT_RETRY_NOW | MQTT_RESTART);
		k_mutex_lock(&mqtt_session_lock, K_FOREVER);
		int err = mqtt_session();

		k_mutex_unlock(&mqtt_session_lock);
		if (err == 0) {
			retry_s = MQTT_RETRY_MIN_S; // It connected: retry soon
			continue;
		}
		LOG_INF("MQTT retry in %u s", retry_s);
		if (k_event_wait(&mqtt_state, MQTT_RETRY_NOW, false, K_SECONDS(retry_s))) {
			retry_s = MQTT_RETRY_MIN_S;
		} else {
			uint32_t max_s = MQTT_RETRY_MAX_S;

#if IS_ENABLED(CONFIG_DASHIO_CERT)
			if (cert_refused) {
				max_s = CERT_RETRY_MAX_S; // Only a new certificate fixes it
			}
#endif
			if (mqtt_sub_stranded) {
				max_s = SUB_REFUSED_RETRY_MAX_S; // Fixed on the server or site
			}
			retry_s = MIN(retry_s * 2, max_s);
		}
		k_event_clear(&mqtt_state, MQTT_RETRY_NOW);
	}
}

int dashio_mqtt_set_enabled(bool enable)
{
	mqtt_wanted = enable;
	if (enable && mqtt_configured) {
		k_event_post(&mqtt_state, MQTT_ENABLED | MQTT_RETRY_NOW);
	} else if (!enable) {
		k_event_clear(&mqtt_state, MQTT_ENABLED); // The session ends within a second
	}
	return 0;
}

bool dashio_mqtt_is_connected(void)
{
	return mqtt_connected;
}

void dashio_mqtt_retry_now(void)
{
	k_event_post(&mqtt_state, MQTT_RETRY_NOW);
}

void dashio_mqtt_restart(void)
{
#if IS_ENABLED(CONFIG_DASHIO_CERT)
	cert_retry_at = 0; // A new certificate: try it now, not after an earlier one's hour
#endif
	k_event_post(&mqtt_state, MQTT_RESTART | MQTT_RETRY_NOW);
}

#if IS_ENABLED(CONFIG_DASHIO_CERT)
bool dashio_mqtt_cert_login(void)
{
	return mqtt_connected && session_cert;
}

void dashio_mqtt_forget_password(void)
{
	/* The client reads it only to connect, and this session logged in with the certificate */
	memset(mqtt_password_buf, 0, sizeof(mqtt_password_buf));
	mqtt_password.size = 0;
}
#endif

int dashio_mqtt_set_login(const char *username, const char *password)
{
	int err;

	/* End any session, then reconfigure the client while none can start */
	k_event_clear(&mqtt_state, MQTT_ENABLED);
	k_mutex_lock(&mqtt_session_lock, K_FOREVER);
	err = dashio_mqtt_client_configure(username, password);
	if (err == 0) {
		err = set_owner_topics();
	}
	k_mutex_unlock(&mqtt_session_lock);
	if (err) {
		LOG_ERR("New Dash login not used: %d", err);
		return err;
	}
	LOG_INF("Reconnecting with the new Dash login");
	return dashio_mqtt_set_enabled(mqtt_wanted);
}

void dashio_mqtt_network(bool up)
{
	if (up) {
		k_event_post(&mqtt_state, MQTT_NETWORK_UP | MQTT_RETRY_NOW);
	} else {
		k_event_clear(&mqtt_state, MQTT_NETWORK_UP);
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
		LOG_DBG("MQTT not connected, message dropped");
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
	int ret = snprintk(dash_send_topic, sizeof(dash_send_topic), "%s/%s/%s", topic_prefix,
			   dashio_device.device_id, dest);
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

/*
 * Publish a message whole, whatever its length. Each MQTT publish is a separate message to the Dash
 * server, so splitting one (as BLE must for its MTU) would deliver broken messages, e.g. a 4 KB SDU
 * UPDATE. The MQTT library sends the payload straight from this buffer.
 */
int mqtt_send_chunky_message(const char *mqtt_topic, const char *message, uint16_t message_length)
{
	if (message == NULL || message_length == 0) {
		return -EINVAL;
	}
	int ret = mqtt_send_message_chunk(mqtt_topic, message, message_length);

	if (ret != 0) {
		if (ret != -ENOTCONN) {
			LOG_ERR("Failed to send MQTT err: %d", ret);
		}
		return ret;
	}
	LOG_INF("--> MQTT Sent Length: %d to topic %s", message_length, mqtt_topic);
	return 0;
}

/* Send an outbound message over MQTT, to the topic for its message type */
static void mqtt_send_tx_buf(struct net_buf *buf)
{
	const struct dashio_tx_meta *meta = dashio_tx_meta(buf);
	int ret;

	if (dashio_conn_is_dash_server(&meta->to)) {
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
		(void)mqtt_send_chunky_message(dash_send_topic, (const char *)buf->data, buf->len);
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

	dashio_rx_message_init(&mqtt_parser);

	/* Setup TLS credentials */
	int ret = dashio_mqtt_setup_tls_credentials();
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

	if (set_owner_topics() != 0) {
		return false;
	}

	mqtt_configured = true;
	(void)dashio_mqtt_set_enabled(mqtt_wanted);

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
