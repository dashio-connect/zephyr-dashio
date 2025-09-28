// dashio_mqtt.c
#ifdef CONFIG_DASHIO_MQTT

#include "dashio_mqtt.h"
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>
#include <zephyr/random/random.h>
#include <zephyr/net/tls_credentials.h>
#include <string.h>
#include <stdio.h>

LOG_MODULE_REGISTER(dashio_mqtt, LOG_LEVEL_DBG);

/* MQTT buffers */
static uint8_t rx_buffer[2048];  /* Increased for TLS */
static uint8_t tx_buffer[2048];  /* Increased for TLS */

/* MQTT client instance */
static struct mqtt_client client;
static struct sockaddr_storage broker_addr;
static dashio_mqtt_event_cb_t event_callback = NULL;
static dashio_mqtt_status_t current_status = DASHIO_MQTT_DISCONNECTED;

/* Client ID buffer */
static char client_id_buf[64];

/* TLS configuration */
static sec_tag_t tls_sec_tags[] = {
    CONFIG_DASHIO_MQTT_CA_CERT_TAG,
    CONFIG_DASHIO_MQTT_CLIENT_CERT_TAG,  /* Optional - only if client cert auth */
};

/* Work queue for MQTT processing */
static K_THREAD_STACK_DEFINE(mqtt_stack, 3072);  /* Increased for TLS */
static struct k_work_q mqtt_work_q;
static struct k_work mqtt_work;

static void send_error_event(int error_code, const char *description)
{
    if (event_callback) {
        dashio_mqtt_event_t evt = {
            .type = DASHIO_MQTT_EVT_ERROR,
            .data.error.error_code = error_code,
            .data.error.description = description
        };
        event_callback(&evt);
    }
}

static void mqtt_evt_handler(struct mqtt_client *const c,
                            const struct mqtt_evt *evt)
{
    dashio_mqtt_event_t dashio_evt;

    switch (evt->type) {
    case MQTT_EVT_CONNACK:
        if (evt->result != 0) {
            LOG_ERR("MQTT connection rejected: %d", evt->result);
            current_status = DASHIO_MQTT_ERROR;
            send_error_event(evt->result, "MQTT connection rejected");
            return;
        }

        LOG_INF("MQTT client connected over TLS");
        current_status = DASHIO_MQTT_CONNECTED;

        dashio_evt.type = DASHIO_MQTT_EVT_CONNECTED;
        if (event_callback) {
            event_callback(&dashio_evt);
        }
        break;

    case MQTT_EVT_DISCONNECT:
        LOG_INF("MQTT client disconnected");
        current_status = DASHIO_MQTT_DISCONNECTED;

        dashio_evt.type = DASHIO_MQTT_EVT_DISCONNECTED;
        if (event_callback) {
            event_callback(&dashio_evt);
        }
        break;

    case MQTT_EVT_PUBLISH:
        LOG_INF("MQTT message received: topic=%.*s",
                evt->param.publish.message.topic.topic.size,
                evt->param.publish.message.topic.topic.utf8);

        dashio_evt.type = DASHIO_MQTT_EVT_MESSAGE_RECEIVED;
        dashio_evt.data.message.topic = evt->param.publish.message.topic.topic.utf8;
        dashio_evt.data.message.payload = evt->param.publish.message.payload.data;
        dashio_evt.data.message.payload_len = evt->param.publish.message.payload.len;

        if (event_callback) {
            event_callback(&dashio_evt);
        }
        break;

    case MQTT_EVT_PUBACK:
        LOG_DBG("MQTT PUBACK received");
        dashio_evt.type = DASHIO_MQTT_EVT_PUBLISH_ACK;
        if (event_callback) {
            event_callback(&dashio_evt);
        }
        break;

    default:
        LOG_WRN("Unhandled MQTT event: %d", evt->type);
        break;
    }
}

static void mqtt_work_handler(struct k_work *work)
{
    int rc;

    while (current_status == DASHIO_MQTT_CONNECTED) {
        rc = mqtt_input(&client);
        if (rc != 0) {
            LOG_ERR("MQTT input error: %d", rc);
            if (rc == -ENOTCONN || rc == -ECONNRESET) {
                current_status = DASHIO_MQTT_DISCONNECTED;
                send_error_event(rc, "Connection lost");
            }
            break;
        }

        rc = mqtt_live(&client);
        if (rc != 0 && rc != -EAGAIN) {
            LOG_ERR("MQTT live error: %d", rc);
            break;
        }

        k_sleep(K_MSEC(100));
    }
}

static int broker_init(const char *hostname, uint16_t port)
{
    struct addrinfo hints, *result;
    char port_str[6];

    snprintf(port_str, sizeof(port_str), "%u", port);

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    int rc = getaddrinfo(hostname, port_str, &hints, &result);
    if (rc != 0) {
        LOG_ERR("Failed to resolve hostname %s: %d", hostname, rc);
        return -1;
    }

    memcpy(&broker_addr, result->ai_addr, result->ai_addrlen);
    freeaddrinfo(result);

    LOG_INF("Resolved %s:%u", hostname, port);
    return 0;
}

static void generate_client_id(const char *prefix)
{
    uint32_t random_id = sys_rand32_get();
    snprintf(client_id_buf, sizeof(client_id_buf), "%s%08x",
             prefix ? prefix : CONFIG_DASHIO_MQTT_CLIENT_ID_PREFIX, random_id);
}

int dashio_mqtt_add_ca_certificate(sec_tag_t tag, const char *cert, size_t cert_len)
{
    int rc = tls_credential_add(tag, TLS_CREDENTIAL_CA_CERTIFICATE, cert, cert_len);
    if (rc < 0) {
        LOG_ERR("Failed to add CA certificate: %d", rc);
        return rc;
    }

    LOG_INF("Added CA certificate with tag %d", tag);
    return 0;
}

int dashio_mqtt_add_client_certificate(sec_tag_t cert_tag, const char *cert, size_t cert_len,
                                      sec_tag_t key_tag, const char *key, size_t key_len)
{
    int rc;

    rc = tls_credential_add(cert_tag, TLS_CREDENTIAL_SERVER_CERTIFICATE, cert, cert_len);
    if (rc < 0) {
        LOG_ERR("Failed to add client certificate: %d", rc);
        return rc;
    }

    rc = tls_credential_add(key_tag, TLS_CREDENTIAL_PRIVATE_KEY, key, key_len);
    if (rc < 0) {
        LOG_ERR("Failed to add client private key: %d", rc);
        tls_credential_delete(cert_tag, TLS_CREDENTIAL_SERVER_CERTIFICATE);
        return rc;
    }

    LOG_INF("Added client certificate (tag %d) and key (tag %d)", cert_tag, key_tag);
    return 0;
}

int dashio_mqtt_remove_certificates(sec_tag_t tag)
{
    /* Try to remove all credential types for this tag */
    tls_credential_delete(tag, TLS_CREDENTIAL_CA_CERTIFICATE);
    tls_credential_delete(tag, TLS_CREDENTIAL_SERVER_CERTIFICATE);
    tls_credential_delete(tag, TLS_CREDENTIAL_PRIVATE_KEY);

    LOG_INF("Removed certificates for tag %d", tag);
    return 0;
}

int dashio_mqtt_init(const dashio_mqtt_config_t *config, dashio_mqtt_event_cb_t callback)
{
    if (!config || !callback) {
        return -EINVAL;
    }

    event_callback = callback;

    /* Initialize work queue */
    k_work_queue_init(&mqtt_work_q);
    k_work_queue_start(&mqtt_work_q, mqtt_stack, K_THREAD_STACK_SIZEOF(mqtt_stack),
                      K_PRIO_COOP(7), NULL);
    k_work_init(&mqtt_work, mqtt_work_handler);

    /* Resolve broker address */
    int rc = broker_init(config->broker_hostname, config->broker_port);
    if (rc != 0) {
        return rc;
    }

    /* Generate client ID if not provided */
    if (config->client_id) {
        strncpy(client_id_buf, config->client_id, sizeof(client_id_buf) - 1);
        client_id_buf[sizeof(client_id_buf) - 1] = '\0';
    } else {
        generate_client_id(CONFIG_DASHIO_MQTT_CLIENT_ID_PREFIX);
    }

    /* Initialize MQTT client */
    mqtt_client_init(&client);

    /* Setup MQTT client parameters */
    client.broker = &broker_addr;
    client.evt_cb = mqtt_evt_handler;
    client.client_id.utf8 = client_id_buf;
    client.client_id.size = strlen(client_id_buf);
    client.password = NULL;
    client.user_name = NULL;
    client.protocol_version = MQTT_VERSION_3_1_1;
    client.keepalive = config->keepalive;
    client.clean_session = config->clean_session ? 1 : 0;

    /* Set username/password if provided */
    if (config->username && strlen(config->username) > 0) {
        client.user_name = config->username;
    }
    if (config->password && strlen(config->password) > 0) {
        client.password = config->password;
    }

    /* Setup will message if provided */
    if (config->will.topic && config->will.message) {
        client.will_topic.utf8 = config->will.topic;
        client.will_topic.size = strlen(config->will.topic);
        client.will_message.utf8 = config->will.message;
        client.will_message.size = strlen(config->will.message);
        client.will_qos = config->will.qos;
        client.will_retain = config->will.retain ? 1 : 0;
    }

    /* Setup buffers */
    client.rx_buf = rx_buffer;
    client.rx_buf_size = sizeof(rx_buffer);
    client.tx_buf = tx_buffer;
    client.tx_buf_size = sizeof(tx_buffer);

    /* Setup TLS configuration - MANDATORY */
    client.transport.type = MQTT_TRANSPORT_SECURE;

    struct mqtt_sec_config *tls_config = &client.transport.tls.config;
    tls_config->peer_verify = config->tls.peer_verify;
    tls_config->cipher_list = NULL;
    tls_config->sec_tag_list = tls_sec_tags;
    tls_config->sec_tag_count = ARRAY_SIZE(tls_sec_tags);
    tls_config->hostname = config->tls.hostname_verify ? config->broker_hostname : NULL;

    LOG_INF("MQTT client initialized with TLS - ID: %s", client_id_buf);
    LOG_INF("TLS peer verify: %d, hostname verify: %s",
            config->tls.peer_verify,
            config->tls.hostname_verify ? "enabled" : "disabled");

    return 0;
}

int dashio_mqtt_init_default(dashio_mqtt_event_cb_t callback)
{
    dashio_mqtt_config_t config = {
        .broker_hostname = CONFIG_DASHIO_MQTT_BROKER_HOSTNAME,
        .broker_port = CONFIG_DASHIO_MQTT_BROKER_PORT,
        .client_id = NULL,  /* Will be auto-generated */
        .username = strlen(CONFIG_DASHIO_MQTT_USERNAME) > 0 ? CONFIG_DASHIO_MQTT_USERNAME : NULL,
        .password = strlen(CONFIG_DASHIO_MQTT_PASSWORD) > 0 ? CONFIG_DASHIO_MQTT_PASSWORD : NULL,
        .keepalive = CONFIG_DASHIO_MQTT_KEEPALIVE,
        .clean_session = CONFIG_DASHIO_MQTT_CLEAN_SESSION,
        .will = {
            .topic = CONFIG_DASHIO_MQTT_WILL_TOPIC,
            .message = CONFIG_DASHIO_MQTT_WILL_MESSAGE,
            .qos = CONFIG_DASHIO_MQTT_QOS,
            .retain = CONFIG_DASHIO_MQTT_RETAIN
        },
        .tls = {
            .ca_cert_tag = CONFIG_DASHIO_MQTT_CA_CERT_TAG,
            .client_cert_tag = CONFIG_DASHIO_MQTT_CLIENT_CERT_TAG,
            .client_key_tag = CONFIG_DASHIO_MQTT_CLIENT_KEY_TAG,
            .hostname_verify = CONFIG_DASHIO_MQTT_TLS_HOSTNAME_VERIFY,
            .peer_verify = CONFIG_DASHIO_MQTT_TLS_PEER_VERIFY
        }
    };

    return dashio_mqtt_init(&config, callback);
}

int dashio_mqtt_connect(void)
{
    if (current_status != DASHIO_MQTT_DISCONNECTED) {
        return -EALREADY;
    }

    current_status = DASHIO_MQTT_CONNECTING;

    LOG_INF("Connecting to MQTT broker with TLS...");

    int rc = mqtt_connect(&client);
    if (rc != 0) {
        LOG_ERR("Failed to connect to MQTT broker: %d", rc);
        current_status = DASHIO_MQTT_ERROR;
        send_error_event(rc, "MQTT connect failed");
        return rc;
    }

    /* Start the work handler */
    k_work_submit_to_queue(&mqtt_work_q, &mqtt_work);

    return 0;
}

int dashio_mqtt_disconnect(void)
{
    if (current_status != DASHIO_MQTT_CONNECTED) {
        return -ENOTCONN;
    }

    int rc = mqtt_disconnect(&client);
    current_status = DASHIO_MQTT_DISCONNECTED;

    return rc;
}

int dashio_mqtt_publish(const char *topic, const void *payload, size_t payload_len,
                       uint8_t qos, bool retain)
{
    if (current_status != DASHIO_MQTT_CONNECTED) {
        return -ENOTCONN;
    }

    struct mqtt_publish_param param = {0};

    param.message.topic.qos = qos;
    param.message.topic.topic.utf8 = topic;
    param.message.topic.topic.size = strlen(topic);
    param.message.payload.data = payload;
    param.message.payload.len = payload_len;
    param.message_id = sys_rand32_get();
    param.dup_flag = 0;
    param.retain_flag = retain ? 1 : 0;

    return mqtt_publish(&client, &param);
}

int dashio_mqtt_publish_simple(const char *topic, const char *message)
{
    return dashio_mqtt_publish(topic, message, strlen(message),
                              CONFIG_DASHIO_MQTT_QOS, CONFIG_DASHIO_MQTT_RETAIN);
}

int dashio_mqtt_subscribe(const char *topic, uint8_t qos)
{
    if (current_status != DASHIO_MQTT_CONNECTED) {
        return -ENOTCONN;
    }

    struct mqtt_topic subscribe_topic = {
        .topic = {
            .utf8 = topic,
            .size = strlen(topic)
        },
        .qos = qos
    };

    struct mqtt_subscription_list subscription_list = {
        .list = &subscribe_topic,
        .list_count = 1,
        .message_id = sys_rand32_get()
    };

    return mqtt_subscribe(&client, &subscription_list);
}

int dashio_mqtt_unsubscribe(const char *topic)
{
    if (current_status != DASHIO_MQTT_CONNECTED) {
        return -ENOTCONN;
    }

    struct mqtt_topic unsubscribe_topic = {
        .topic = {
            .utf8 = topic,
            .size = strlen(topic)
        }
    };

    struct mqtt_subscription_list subscription_list = {
        .list = &unsubscribe_topic,
        .list_count = 1,
        .message_id = sys_rand32_get()
    };

    return mqtt_unsubscribe(&client, &subscription_list);
}

dashio_mqtt_status_t dashio_mqtt_get_status(void)
{
    return current_status;
}

#endif /* CONFIG_DASHIO_MQTT */